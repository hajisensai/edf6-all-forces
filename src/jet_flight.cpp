// NPC jets' flight (jet.cpp): a wing's guidance and attitude (JetSteer, Attitude, its elevons), a rotor craft's
// (Hover, the carrier's nacelles), and what keeps either flying: the ground, the ceiling, the world's walls and
// the walls it learns.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "arrival_frame.h"
#include "jet_internal.h"
#include "plugin_work_probe.h"
#include "support_arrival.h"
#include "gear.h"
#include "jet_pullout.h"
#include "hover_lift.h"
#include "wing_engine.h"
#include "flight_wind.h"
#include "nacelle_reach.h"
#include "support_entry.h"
#include <cwchar>
#include "config.h"
#include "plugin_log.h"
#include "booster.h"
#include "mapbounds.h"
#include "origin_shift.h"

namespace crew {
namespace jet {
namespace {
// The stock input (0x6543A0) pushes the body under the ceiling *(*(image+kCeiling)+0x3C) every frame.
constexpr std::size_t kCeiling=0x20B2998,kCeilingY=0x3C;
// m/s^2 of speed lost per g pulled over 1 (induced drag): with thrust that sustains 1 + thrust/kTurnBleed
// g (strike ~4.3, fighter 6); harder it slows, and the turn tightens, as a wing does.
constexpr float kTurnBleed=3.0f;
// s: the path turns toward `want` at angle/kSteerTau (at most maxG). Turning at maxG until within a frame's
// turn and then snapping onto it (as before) asked full bank one frame and none the next: in the patrol
// circle the jets flicked between level and knife edge.
constexpr float kSteerTau=0.5f;
// On the bombing run it turns at most kBombG and closes on the line over kBombTau: the stock bomber flies
// dead straight; at the strike jet's 5 g and 0.5 s the BOMBER401 (120 m/s) rolled past 90 degrees
// righting its line on 2026-10-03.
constexpr float kBombG=1.5f,kBombTau=2.0f;
// kBodyTop (jet_internal.h), 250 m/s = 900 km/h: Havok caps every dynamic body at its motion properties'
// maxLinearSpeed (hknpMotionProperties+0x10, 200 m/s in the preset the vehicles use): the 18:58 run's jets
// commanded 260-360 m/s flew 200-211, so turn radius, lead and bomb release were planned for a speed never
// flown. Since 2026-10-04 a jet body gets its own copy of the motion properties with a 600 m/s cap
// (jetprops.cpp), so the old 200 m/s Havok cap no longer binds. Past 250 the 5 g turn radius (1275 m) times the
// wall margin (Guard) no longer fits inside the world walls (the play edge, world.h PlayEdge).
// Patrol: the speed that holds the patrol circle at a 60 degree bank (tan 1.73, 2 g), between kLoiterMin
// times the stall speed and cruise. At cruise the circle took 5 g and 78 degrees of bank the whole time; at
// 45 degrees (until 2026-10-04) it crawled round at 100 m/s.
constexpr float kLoiterTan=1.73f,kLoiterMin=1.15f;
constexpr float kAttGain=6.0f;         // 1/s: the body closes on the attitude it should have this fast
constexpr float kNegG=1.0f;            // g: the most it pushes (lift down the body's up)
constexpr float kPushAngle=0.35f;      // rad: a turn down by less than this is pushed, not rolled into (JetSteer)
constexpr float kLookAhead=2.5f;       // s: the ground and the ceiling are checked this far ahead too
// Angle of attack (JetSteer, PitchBy): the nose rides kAoaPerG (1.5 deg) above the path per g pulled at cruise,
// more as it slows (lift ~ aoa * speed^2), kAoaMin to kAoaMax (-3 to 10 deg), eased over kAoaTau s. Only pitch:
// the body has no sideslip, and its control surfaces/vectoring are not bones it can move (see docs/re/jet-model-re.md).
constexpr float kAoaPerG=0.026f,kAoaMin=-0.05f,kAoaMax=0.17f,kAoaTau=0.3f;
// The body is held back by what the plugin does not see (the map's edge, buildings, other jets): it is
// blocked once for kBlockedMs it made less than kBlockedPart of the commanded way along it. The command
// then follows the body (along what holds it), and the obstacle, unless another jet or something near the
// ground, is learned as a wall that Guard turns off before. A learned wall is a vertical plane only kWallSpan
// either side of where it was met (a building's face, a stretch of the map's edge: not the whole map cut in two),
// and is forgotten kWallLifeMs after it was last met.
constexpr float kBlockedPart=0.5f,kWallJet=60.0f,kWallGround=40.0f,kWallSame=60.0f,kWallSpan=400.0f;
constexpr ULONGLONG kBlockedMs=250,kWallLifeMs=120000;
// The Havok broadphase ends at 3000 m a side: the play edge (world.h PlayEdge: 2400 stock, the big map's ground edge)
// keeps the jets in (jet.cpp deletes one past kWorldGoneIn of the world's edge), with its soft edge inside it (SoftEdge,
// airbound.h): no learned wall takes its place.
// Diving it must keep the height a maxG pull-out takes (v^2/(n g) (1 - cos dive)) plus the sink (gravity
// along the path speeding it up) while it gets ready: kReact seconds, and the roll that turns its lift up
// (RollToLift). With kReact alone a fighter diving inverted at an air target began to pull at 75 m, 92 m/s
// down, and went through the ground (2026-10-03).
constexpr float kReact=1.0f;
// Elevons (EDF6VC_JET.MRAB, tools/mdb_jet.py, docs/notes/mdb-format.md §3-4): the tailless bomber's outer
// trailing edges, bones elevon_L/R under bomber501, hinged along their local X. The model instance is at
// veh+kModelInst (bone records at +kInstBones, kBoneStride each, name at +0, local 4x4 at +kBoneLocal,
// count at +kInstBoneCount); local = Rx(theta) x bind (row vectors), theta > 0 = trailing edge up. Both up
// pitch the nose up, opposite they roll: kElevonMax at the full pitch rate (maxG) or roll rate, moved at
// most kElevonRate. The engine makes world = local x parent world each frame.
constexpr std::size_t kModelInst=0xEE0,kInstBones=0x10,kBoneAuto=0x8,kBoneLocal=0x70;   // count, stride: body506.h
// (2026-10-05, the user: the control surfaces should visibly move: kElevonGain times the turn's share of its most, up to
// kElevonMax ~29 deg, kElevonRate fast: an ordinary turn shows them deflected, not a degree or two.)
constexpr float kElevonMax=0.5f,kElevonRate=4.0f,kElevonGain=3.0f;
const wchar_t* const kElevonNames[2]={L"elevon_L",L"elevon_R"};
// The carrier's thrusters (docs/re/jet-model-re.md §6): the V508 transport's four nacelles, bones boosterF_l/r and
// boosterB_l/r under body, each bound level (nose +z) at its mount, hinged along its local X like the elevons.
// The stock Transporter508 tilts them only by its CAS clips (hover_start: 0 -> -90 deg about X, the nacelle's
// nose up, its thrust along the body's up; hover_end back; fly level), which the carrier (the V506's CAS) never
// plays. The plugin poses them (Thrusters) along the thrust its flight asks for: theta = atan2(-up, forward) of
// that thrust in the body (-90 deg hovering, toward 0 flying forward, past -90 braking), within
// [-kThrustBack, 0], at most kThrustRate; turning, the nacelles on either side tilt kThrustYaw apart (a
// tilt-rotor's yaw in the hover).
constexpr float kThrustBack=nacelle::kMostBack,kThrustRate=0.8f,kThrustYaw=0.25f;
constexpr float kNacelleFar=50.0f;   // m: a bottom this far over the ground leaves the nacelles free (they reach 5.2 m)
const wchar_t* const kThrusterNames[4]={L"boosterF_l",L"boosterF_r",L"boosterB_l",L"boosterB_r"};
// The Primer fighter's wings (Flap): both beat kFlapAmplitude rad about their bones' local X (the model's forward)
// kFlapHz times a second, faster (up to kFlapHzMost) the more it climbs or speeds up; each downstroke lifts it
// (kFlapLift m/s^2 at the stroke's middle, none on the upstroke): it flies in beats. kFlapUp: the sign of theta that
// raises each wing's tip (pylib/primer_fighter_model.py).
const wchar_t* const kWingNames[2]={L"wing_l",L"wing_r"};
constexpr float kFlapAmplitude=0.6f,kFlapHz=2.5f,kFlapHzMost=4.5f,kFlapLift=14.0f;
constexpr float kFlapUp[2]={1.0f,-1.0f};
// The ground under a jet is body506's GroundClearance: under the ground a ray down sees nothing, so a jet that
// went through it was once taken for one over a void, Guard let it be, and it flew on under the map
// (2026-10-03: a fighter 5 s down to -109, drones to -310); its ray from above finds the surface then.

// The walls learned this mission (see kWallSpan): where one was met and its horizontal normal, into it.
struct Wall { float at[3],n[3]; ULONGLONG seen; bool on; };
constexpr int kLearnedWalls=16;
Wall learned[kLearnedWalls]{};
OriginShiftHook wallShift([](const float* off) noexcept { for(Wall& w:learned)if(w.on)AddOffset(w.at,off); });

// m from `pos` to wall `w`'s plane along its normal (negative: past it).
float Gap(const Wall& w,const float* pos) noexcept { return (w.at[0]-pos[0])*w.n[0]+(w.at[2]-pos[2])*w.n[2]; }
// Whether learned wall `w` is there for `pos`: met within kWallLifeMs, and `pos` within kWallSpan of where along it.
bool Holds(const Wall& w,const float* pos,ULONGLONG ms) noexcept {
    if(!w.on || ms-w.seen>kWallLifeMs)return false;
    const float along=-(pos[0]-w.at[0])*w.n[2]+(pos[2]-w.at[2])*w.n[0];
    return std::fabs(along)<=kWallSpan;
}

// Learns the wall met at `at` facing `n`, or moves up the one it is (same facing, within kWallSame of its plane
// and kWallSpan along it); a new one takes a forgotten wall's place, else the oldest's.
void LearnWall(const float* at,const float* n,ULONGLONG ms) noexcept {
    for(auto& w:learned) {
        if(!Holds(w,at,ms) || Dot(w.n,n)<0.9f || std::fabs(Gap(w,at))>kWallSame)continue;
        std::memcpy(w.at,at,12);w.seen=ms;
        return;
    }
    Wall* oldest=&learned[0];
    for(auto& w:learned) {
        if(!w.on || ms-w.seen>kWallLifeMs){oldest=&w;break;}
        if(w.seen<oldest->seen)oldest=&w;
    }
    std::memcpy(oldest->at,at,12);std::memcpy(oldest->n,n,12);oldest->seen=ms;oldest->on=true;
    Log("JET wall learned at (%.0f,%.0f,%.0f) facing (%.2f,%.2f)",at[0],at[1],at[2],n[0],n[2]);
}

// Another jet within kWallJet of `pos` (what a jet runs into is no wall).
bool JetNear(const Jet& self,const float* pos,ULONGLONG ms) noexcept {
    for(const auto& o:jets) {
        if(&o==&self || !Flown(o,ms))continue;
        const float d[3]={o.m.prevPos[0]-pos[0],o.m.prevPos[1]-pos[1],o.m.prevPos[2]-pos[2]};
        if(Dot(d,d)<kWallJet*kWallJet)return true;
    }
    return false;
}

// `want` turned off wall `w` from a turn's radius `r` out (more closing fast), never flown into.
void TurnOff(const Wall& w,const Jet& j,const float* pos,float r,float* want,float least=0.0f) noexcept {
    const float gap=Gap(w,pos);
    const float closing=j.m.vel[0]*w.n[0]+j.m.vel[2]*w.n[2];
    const float turn=r*1.5f+(closing>0.0f ? closing*kReact : 0.0f),reach=turn>least ? turn : least;
    if(gap>reach)return;
    const float push=Clamp(1.0f-gap/reach,0.2f,1.0f),into=want[0]*w.n[0]+want[2]*w.n[2];
    if(into<=-push)return;
    want[0]-=w.n[0]*(into+push);want[2]-=w.n[2]*(into+push);
    Normalize(want);
}

// Radians the body must roll before its lift points up out of a dive: from its up to the world's up square
// to its track. Inverted (bank 160-180) that is near pi, 1.2-1.3 s for a fighter, all of it falling.
float RollToLift(const Jet& j) noexcept {
    const float* m=reinterpret_cast<const float*>(j.Vehicle()+kMatrix);
    float up[3]={m[4],m[5],m[6]},dir[3]={j.m.vel[0],j.m.vel[1],j.m.vel[2]};
    if(!Normalize(up) || !Normalize(dir))return 0.0f;
    float lift[3]={-dir[0]*dir[1],1.0f-dir[1]*dir[1],-dir[2]*dir[1]};
    if(!Normalize(lift))return 0.0f;   // straight down: any roll pulls out
    return std::acos(Clamp(Dot(up,lift),-1.0f,1.0f));
}

// The path's turn time constant for kind `k` pulling at most `maxG`, no shorter than `least`: no shorter than the time
// its roll rate takes to bring it out of its steepest bank either. Closing on its heading at angle/tau the turn asks the
// bank to come off at bank/tau; asked faster than k.roll, the bank lags its command and the heading runs on past and
// back (the gunship, 0.3 rad/s: 27 deg of bank still swinging 20 s after a 30 deg heading step; --wobble-suite).
float SteerTau(const Kind& k,float maxG,float least) noexcept {
    const float bank=maxG>1.0f ? std::acos(1.0f/maxG) : 0.0f;   // the level turn's bank at maxG
    const float rollOut=k.roll>0.0f ? bank/k.roll : 0.0f;
    return rollOut>least ? rollOut : least;
}

// A wing's flight step. The lift it wants: gravity held up plus the turn toward `want` (unit), at most
// maxG; `up` gets that lift's direction across the path, where Attitude rolls the body. The lift it gets
// is only along the body's up as it is (`bodyUp`), at most maxG and kNegG pushing: so it banks first and
// then turns, like a wing, instead of sliding round. The speed closes on `speed` at thrust/brake, while
// gravity along the path takes it off climbing and adds it diving.
void JetSteer(Jet& j,const Kind& k,const float* fwd,const float* bodyUp,const float* want,float speed,float dt,float* up,
              const fixedwing::AirMotion& airMotion) noexcept {
    const bool bombing=j.mode==Mode::bomb;
    // Its stores (BurdenOf): the same wing lifts fewer g of a heavier jet, the same engine speeds it up less, and
    // their drag takes off top speed (drag ~ v^2: the speed it can hold falls as the root of 1 + their share).
    const float mass=j.flightSolver.Load(j.burden.mass);
    const float maxG=(bombing ? kBombG : k.maxG)/mass,tau=SteerTau(k,maxG,bombing ? kBombTau : kSteerTau);
    speed=HeldSpeed(j.burden,speed);
    float heading[3]{};
    want=airMotion.Course(want,speed,heading);
    float dir[3];airMotion.Relative(j.m.vel,dir);
    float s=Len(dir);
    if(s<1.0f || !Normalize(dir)){std::memcpy(dir,fwd,12);s=k.minSpeed;}
    const float most=maxG*kG/(s>k.minSpeed ? s : k.minSpeed)*dt;
    // The angle off `want` from its sine and cosine both (atan2): acos alone rounds every angle under ~3.5e-4 rad to 0
    // in float (its cosine reads 1). That 0 had the path snapped onto `want` in one frame, the lift asking the whole
    // residual over dt instead of over kSteerTau (30x the gain): on a level run the body rolled +-5 deg every 0.45 s
    // round a heading off by 2e-4 rad (the user, 2026-11-27: 「飞机会左右摇摆，即便是在平飞的时候」; --wobble-suite).
    float axis[3];Cross(dir,want,axis);
    const float sine=Len(axis),angle=std::atan2(sine,Dot(dir,want));
    const float eased=angle*(dt<tau ? dt/tau : 1.0f);
    const float turn=eased<most ? eased : most;
    float next[3];
    if(sine>1e-6f) {
        for(int i=0;i<3;++i)axis[i]/=sine;
        float side[3];Cross(axis,dir,side);   // in the turn plane, toward `want`
        for(int i=0;i<3;++i)next[i]=dir[i]*std::cos(turn)+side[i]*std::sin(turn);
    } else if(angle<1.0f) {
        // On it to float's resolution: the same share of what is left (no plane to turn in, none needed).
        const float share=angle>0.0f ? turn/angle : 0.0f;
        for(int i=0;i<3;++i)next[i]=dir[i]+(want[i]-dir[i])*share;
    } else {
        // Straight away from it: any turn plane, the world's up square to the path (else its x).
        float side[3]={-dir[0]*dir[1],1.0f-dir[1]*dir[1],-dir[2]*dir[1]};
        if(!Normalize(side)){side[0]=1;side[1]=0;side[2]=0;}
        for(int i=0;i<3;++i)next[i]=dir[i]*std::cos(turn)+side[i]*std::sin(turn);
    }
    if(!Normalize(next))std::memcpy(next,dir,12);
    float lift[3]={0,kG,0};
    for(int i=0;i<3;++i)lift[i]+=(next[i]-dir[i])/dt*s;
    const float along=Dot(lift,dir);
    for(int i=0;i<3;++i)lift[i]-=dir[i]*along;
    std::memcpy(up,lift,12);
    if(!Normalize(up)){up[0]=0;up[1]=1;up[2]=0;}
    // A small push (the path wanted under it by less than kPushAngle: the lift asked for points down): pushed, upright,
    // at what kNegG gives, instead of rolled inverted to pull. Rolled over for a few degrees, a strike jet rolling in
    // on a dive from 150 or 450 m over its target spent the dive inverted, its nose off the target, and was still
    // inverted where it had to pull out (2026-10-06 offline, tools/jet_obstacle_sim.cpp --selftest; the log's
    // multirole that hit the ground had dived at bank 165-180).
    float sky[3]={-dir[0]*dir[1],1.0f-dir[1]*dir[1],-dir[2]*dir[1]};   // the world's up square to the path
    if(angle<kPushAngle && Dot(up,sky)<0.0f && Normalize(sky)) {
        const float d=Dot(up,dir);
        for(int i=0;i<3;++i)up[i]=-(up[i]-dir[i]*d);
        if(!Normalize(up))std::memcpy(up,sky,12);
    }
    // What the wing gives along the body's up now, and the path that bends.
    const float pull=Clamp(Dot(lift,bodyUp),-kNegG*kG,(bombing ? maxG+1.0f : maxG)*kG);
    float acc[3]={bodyUp[0]*pull,bodyUp[1]*pull-kG,bodyUp[2]*pull};
    const float accAlong=Dot(acc,dir);
    for(int i=0;i<3;++i)next[i]=dir[i]+(acc[i]-dir[i]*accAlong)*dt/s;
    if(!Normalize(next))std::memcpy(next,dir,12);
    const float bleed=pull>kG ? (pull/kG-1.0f)*kTurnBleed : 0.0f;
    // The engine (wing_engine.h): the thrust this speed command takes, the lever following it (the sound, the exhaust).
    const wing::SpeedStep step=wing::Speed(s,speed,k.cruise,k.thrust/mass,k.brake,next[1],bleed,kG,dt);
    s=step.speed;
    j.m.power=wing::Lever(j.m.power,step.demand,dt);
    const float top=j.m.top>0.0f ? j.m.top : k.attack*1.3f;
    s=Clamp(s,k.minSpeed*0.8f,top<kBodyTop ? top : kBodyTop);
    airMotion.World(next,s,kBodyTop,j.m.vel);
    // The nose rides above the path by what the wing needs: more pulling, more slowly (lift ~ aoa * speed^2).
    const float slow=k.cruise/s;
    const float aoaWant=Clamp(kAoaPerG*(pull/kG)*slow*slow,kAoaMin,kAoaMax);
    j.m.aoa+=(aoaWant-j.m.aoa)*(dt<kAoaTau ? dt/kAoaTau : 1.0f);
}

// `nose` and `up` (unit, square) pitched up by `aoa` about their right.
void PitchBy(float aoa,float* nose,float* up) noexcept {
    const float c=std::cos(aoa),s=std::sin(aoa);
    for(int i=0;i<3;++i){const float n=nose[i],u=up[i];nose[i]=n*c+u*s;up[i]=u*c-n*s;}
}

// The angular velocity that turns the body's rows onto `nose` and `up` (body506 BodyAttitude), kAttGain,
// at most the kind's roll rate.
void Attitude(Jet& j,const Kind& k,const unsigned char* v,const float* nose,const float* up) noexcept {
    BodyAttitude(v,nose,up,kAttGain,k.roll,j.m.omega);
}

// The bone record named `name` in model instance `inst`, or nullptr (body506 BoneRecord506).
unsigned char* BoneRecord(const unsigned char* inst,const wchar_t* name) noexcept { return BoneRecord506(inst,name); }

// The `n` bones `names` of v's model (looked up again only when the model's bone array changes): true with all
// of them there. `what` names them in the log.
bool FindSurfaces(Jet& j,const unsigned char* v,const wchar_t* const* names,int n,const char* what) noexcept {
    const unsigned char* inst=v+kModelInst;
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    if(!bones)return false;
    Surfaces& s=j.surf;
    if(bones==s.model)return s.count==n;
    s=Surfaces{};s.model=bones;s.fresh=true;
    int found=0;
    for(int i=0;i<n;++i) {
        s.rec[i]=BoneRecord(inst,names[i]);
        if(!s.rec[i])continue;
        std::memcpy(s.bind[i],s.rec[i]+kBoneLocal,64);
        ++found;
    }
    s.count=found==n ? n : 0;
    Log("JET v=%p %s: %d of %d found (auto %d/%d) among %d bones",v,what,found,n,s.rec[0] ? s.rec[0][kBoneAuto] : -1,
        s.rec[n-1] ? s.rec[n-1][kBoneAuto] : -1,At<std::int32_t>(inst,kInstBoneCount));
    return s.count==n;
}

// Each found surface turned toward want[i] (rad about its local X, theta > 0: its -z end up) at most `rate`:
// local = Rx(theta) x bind (row vectors; see kElevonMax). The first pose after FindSurfaces snaps.
void PoseSurfaces(Jet& j,const float* want,float rate,float dt,const char* what) noexcept {
    Surfaces& s=j.surf;
    // Something else writing them (the animation) would undo every frame: said once.
    bool rewritten=false;
    for(int i=0;i<s.count;++i)rewritten|=s.written && std::memcmp(s.rec[i]+kBoneLocal,s.set[i],64)!=0;
    if(rewritten && !s.logged){s.logged=true;Log("JET v=%p %s: their local matrices were rewritten by the game between frames",j.Vehicle(),what);}
    for(int i=0;i<s.count;++i) {
        s.at[i]=s.fresh ? want[i] : s.at[i]+Clamp(want[i]-s.at[i],-rate*dt,rate*dt);
        const float co=std::cos(s.at[i]),si=std::sin(s.at[i]);
        const float* b=s.bind[i];
        float* o=s.set[i];
        for(int x=0;x<4;++x) {
            o[x]=b[x];
            o[4+x]=co*b[4+x]+si*b[8+x];
            o[8+x]=-si*b[4+x]+co*b[8+x];
            o[12+x]=b[12+x];
        }
        std::memcpy(s.rec[i]+kBoneLocal,o,64);
    }
    s.fresh=false;s.written=s.count>0;
}

// The Primer fighter's wings beating (see kFlapAmplitude); its velocity lifted by each downstroke.
void Flap(Jet& j,const Kind& k,unsigned char* v,float dt) noexcept {
    if(!FindSurfaces(j,v,kWingNames,2,"wings"))return;
    const float s=Len(j.m.vel),work=Clamp((j.m.vel[1]/10.0f)+(k.attack-s)/k.attack,0.0f,1.0f);
    j.m.flap+=(kFlapHz+(kFlapHzMost-kFlapHz)*work)*2.0f*kPi*dt;
    if(j.m.flap>2.0f*kPi)j.m.flap-=2.0f*kPi;
    const float stroke=std::sin(j.m.flap);   // > 0 going up, < 0 going down
    const float want[2]={kFlapUp[0]*kFlapAmplitude*stroke,kFlapUp[1]*kFlapAmplitude*stroke};
    PoseSurfaces(j,want,100.0f,dt,"wings");
    const float down=-std::cos(j.m.flap);   // the stroke's speed downward: the lift comes then
    if(down>0.0f)j.m.vel[1]+=kFlapLift*down*dt;
}

// The elevons after the commanded turn (see kElevonMax).
void Elevons(Jet& j,const Kind& k,unsigned char* v,float dt) noexcept {
    if(!FindSurfaces(j,v,kElevonNames,2,"elevons"))return;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    const float* r=m;const float* u=m+4;const float* f=m+8;   // r: the model's +x, the right wing
    float c[3];
    Cross(j.m.omega,f,c);const float pitch=Dot(c,u);           // nose toward the body's up
    Cross(j.m.omega,r,c);const float roll=-Dot(c,u);           // right wing going down
    const float s=Len(j.m.vel),pitchMax=k.maxG*kG/(s>k.minSpeed ? s : k.minSpeed);
    const float p=Clamp(kElevonGain*pitch/pitchMax,-1.0f,1.0f),q=Clamp(kElevonGain*roll/k.roll,-1.0f,1.0f);
    const float want[2]={Clamp((p-q)*kElevonMax,-kElevonMax,kElevonMax),Clamp((p+q)*kElevonMax,-kElevonMax,kElevonMax)};
    PoseSurfaces(j,want,kElevonRate,dt,"elevons");
}
}  // namespace

void SetMode(Jet& j,Mode m,ULONGLONG ms) noexcept {
    if(j.mode==m)return;
    if(Cfg().debug)Log("JET v=%p %s -> %s",j.Vehicle(),kModeNames[static_cast<int>(j.mode)],kModeNames[static_cast<int>(m)]);
    j.mode=m;j.modeAt=ms;
}

bool EnterPhase(Jet& j,jetphase::Event e,ULONGLONG ms) noexcept {
    const jetphase::Phase was=j.phase;
    if(!jetphase::Transition(j.phase,e))return false;
    j.phaseAt=ms;
    if(jetphase::Leaving(j.phase) || jetphase::Leaving(was)) {
        if(Cfg().debug && j.mode!=Mode::patrol)
            Log("JET v=%p %s -> patrol (%s)",j.Vehicle(),kModeNames[static_cast<int>(j.mode)],jetphase::Name(j.phase));
        j.mode=Mode::patrol;j.modeAt=ms;
    }
    if(Cfg().debug && j.phase!=was)Log("JET v=%p phase %s -> %s",j.Vehicle(),jetphase::Name(was),jetphase::Name(j.phase));
    return true;
}

void Withdraw(Jet& j,const char* why,ULONGLONG ms) noexcept {
    if(!EnterPhase(j,jetphase::Event::withdraw,ms))return;   // withdrawing already
    j.why=why;
    Log("JET v=%p withdraws: %s",j.Vehicle(),why);
}

void Away(Jet& j,const Kind& kind,const float* pos,const float* nose,const float* viewer,bool walled,ULONGLONG ms,float* want,
          float* speed) noexcept {
    const bool bomber=j.bay.bombSpeed>0.0f;
    const bool sortie=j.sortie.pass!=SortiePass::none;
    float away[3]={pos[0]-viewer[0],0,pos[2]-viewer[2]};
    if(sortie)SortieAway(j,away);   // its lane's break: the flight fans out (flight_spread.h)
    else if(bomber)std::memcpy(away,j.bay.bombDir,12);
    if(!Normalize(away)){away[0]=nose[0];away[2]=nose[2];}
    const float top=CeilingY()-kCeilingGap*2.0f,climb=viewer[1]+kWithdrawClimb;
    // A sortie climbs out steadily off its pass (strike::EgressHeight): told to level kWithdrawClimb over the player it
    // overshot by 80 m and rolled inverted to push back down (2026-12-10 log, bank 150-180 deg).
    Level(pos,away,sortie ? strike::EgressHeight(pos[1],top) : climb<top ? climb : top,want);
    *speed=bomber && j.bay.bombSpeed>kind.attack ? j.bay.bombSpeed : kind.attack;
    if(sortie) {
        float lo[2],hi[2];support::GroundEdge(FrameFor(viewer,0.0f).area,lo,hi);
        // A pass can start off the map. Only the edge it is heading out through ends the flight.
        const bool crossed=(away[0]>0.0f && pos[0]>=hi[0]) || (away[0]<0.0f && pos[0]<=lo[0]) ||
                           (away[2]>0.0f && pos[2]>=hi[1]) || (away[2]<0.0f && pos[2]<=lo[1]);
        if(crossed && !j.reap) {
            Log("JET v=%p crossed the mission boundary (%.0f,%.0f): deleting",j.Vehicle(),pos[0],pos[2]);
            j.reap=true;
        }
        return;
    }
    const float d[3]={pos[0]-viewer[0],pos[1]-viewer[1],pos[2]-viewer[2]};
    const float gone=Len(d),turn=Len(j.m.vel)*Len(j.m.vel)/(kind.maxG*kG);
    const bool edge=walled || NearWall(j,pos,turn*1.5f,ms);
    const bool stalled=gone>kWithdrawNear && (ms-j.phaseAt>kWithdrawStuckMs || edge);
    if(ArrivalAircraftGone(pos,viewer,stalled)) {
        if(!j.reap)Log("JET v=%p out of sight (%.0f m from the player%s): deleting",j.Vehicle(),gone,
                       stalled ? (edge ? ", held by the map's wall" : ", past kWithdrawStuckMs") : "");
        j.reap=true;
    }
}


// The carrier's nacelles along the thrust Hover asked for (see kThrustBack). A nacelle's thrust, along its nose
// (local +z) turned theta about X, is (0, -sin theta, cos theta) in the body: theta = atan2(-up, forward). Its
// yaw: a nacelle at body x tilted forward pushes the body round its up by -x times that (r x F), so to turn at
// the yaw rate the body is told (omega . up) each nacelle tilts -sign(x) of kThrustYaw forward.
void Thrusters(Jet& j,const Kind& k,unsigned char* v,float dt,ULONGLONG ms,float clear) noexcept {
    if(!FindSurfaces(j,v,kThrusterNames,4,"thrusters"))return;
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    float u[3]={m[4],m[5],m[6]},f[3]={m[8],m[9],m[10]};
    if(!Normalize(u) || !Normalize(f))return;
    const float up=Dot(j.m.thrust,u),fwd=Dot(j.m.thrust,f);
    const float tilt=Clamp(std::atan2(-up,fwd),-kThrustBack,0.0f);
    const float yaw=Clamp(Dot(j.m.omega,u)/k.roll,-1.0f,1.0f)*kThrustYaw;
    const nacelle::Reach& reach=j.liftFans ? nacelle::kHelicarrier : nacelle::kV508;   // whose nacelles (NewEntry)
    float want[4];
    for(int i=0;i<4;++i) {
        const float side=j.surf.bind[i][12]>=0.0f ? 1.0f : -1.0f;   // the nacelle's x in the body
        want[i]=Clamp(tilt-side*yaw,-kThrustBack,0.0f);
        // Near the ground no further than keeps it over the ground (nacelle_reach.h, the table of its model; F_l, F_r the
        // front pair).
        if(clear<kNacelleFar)want[i]=std::fmax(want[i],nacelle::MostTilt(i<2 ? reach.front : reach.back,-clear,-kThrustBack));
    }
    PoseSurfaces(j,want,kThrustRate,dt,"thrusters");
    // The stock Booster flame on each nozzle (its model's nozzle bones, one on each pod: booster.cpp), with the engine
    // (Hover's power): half at idle, full at all of it. It was the thrust over gravity, so full from the hover on: the same
    // flame hovering, cruising or climbing. After the pods are posed: the flames take the pods' tilt of this frame. The
    // arrival's smoke from the same nozzles, as a jet's (Wing).
    JetFlames(v,Clamp(0.5f+0.5f*j.m.power,0.5f,1.0f),false,ms);
    JetSmoke(v,Entering(j,ms),ms);
    if(Cfg().debug && ms-j.m.thrustLogAt>1000) {
        j.m.thrustLogAt=ms;
        Log("JET v=%p thrusters: thrust %.1f m/s^2 (up %.1f, fwd %.1f) tilt %.0f deg, yaw %.0f deg, at F %.0f/%.0f B %.0f/%.0f",v,
            Len(j.m.thrust),up,fwd,tilt*180.0f/kPi,yaw*180.0f/kPi,j.surf.at[0]*180.0f/kPi,j.surf.at[1]*180.0f/kPi,
            j.surf.at[2]*180.0f/kPi,j.surf.at[3]*180.0f/kPi);
    }
}

// The Arsenal Bird's propellers (pylib/salvo_model.py PROP_BONES; the user, 2026-11-29: 「螺旋桨不动」): the blade sets of
// its eight pushers, each rigid on a bone at its hub, in order of the engines' x, each engine's forward set first, turning
// about the bone's local z (the nose's axis): local = Rz(theta) x bind (row vectors), the bind its skeleton's (BoneBind506).
// Each engine's two sets turn opposite ways (contra-rotating), the left wing's the right's mirror, a turn every
// kPropTurnMs of game time: the angle is the time's, so every machine shows its copy the same with nothing sent, and no
// state is kept but the bones' places (PropBones, looked up again when the instance's bone array is another).
namespace {
constexpr int kPropBones=16;
const wchar_t* const kPropNames[kPropBones]={L"ab_prop00",L"ab_prop01",L"ab_prop02",L"ab_prop03",L"ab_prop04",L"ab_prop05",
                                           L"ab_prop06",L"ab_prop07",L"ab_prop08",L"ab_prop09",L"ab_prop10",L"ab_prop11",
                                           L"ab_prop12",L"ab_prop13",L"ab_prop14",L"ab_prop15"};
constexpr ULONGLONG kPropTurnMs=400;   // 2.5 turns a second: 15 degrees a frame at 60 Hz, a quarter of the 4 blades' 90
// Model instances whose propellers are looked up (more Arsenal Birds at once than this: looked up again as they come).
constexpr int kPropModels=4;
struct PropBones {
    const unsigned char* bones;   // the instance's bone array they are in (null: free)
    std::int32_t count;           // ...its bone count
    const void* name0;            // the first one's name pointer (its skeleton's): another model in a reused array differs
    int at[kPropBones];           // each one's index in it
    float bind[kPropBones][16];
    bool ok;                      // all there (else: an install without them, said once)
};
PropBones propBones[kPropModels];
int propNext;

PropBones* PropsOf(unsigned char* v) noexcept {
    const unsigned char* inst=v+kModelInst506;
    const auto bones=At<const unsigned char*>(inst,kInstBones506);
    const auto count=At<std::int32_t>(inst,kInstBoneCount);
    if(!bones || count<=0 || count>256)return nullptr;
    for(auto& p:propBones) {
        if(p.bones!=bones || p.count!=count)continue;
        if(!p.ok || At<const void*>(bones+static_cast<std::size_t>(p.at[0])*kBoneStride,0)==p.name0)return &p;
        p.bones=nullptr;   // a reused array: another model's bones now
    }
    PropBones& p=propBones[propNext];
    propNext=(propNext+1)%kPropModels;
    p=PropBones{};p.bones=bones;p.count=count;
    int found=0;
    for(int i=0;i<kPropBones;++i) {
        const unsigned char* rec=BoneRecord506(inst,kPropNames[i]);
        if(!rec || !BoneBind506(inst,rec,p.bind[i]))continue;
        p.at[i]=static_cast<int>((rec-bones)/static_cast<std::ptrdiff_t>(kBoneStride));
        ++found;
    }
    p.ok=found==kPropBones;
    if(p.ok)p.name0=At<const void*>(bones+static_cast<std::size_t>(p.at[0])*kBoneStride,0);
    Log("JET v=%p propellers: %d of %d found among %d bones",v,found,kPropBones,count);
    return &p;
}
}  // namespace

void SpinProps(unsigned char* v,ULONGLONG ms) noexcept {
    const PropBones* p=PropsOf(v);
    if(!p || !p->ok)return;
    auto* const bones=At<unsigned char*>(v+kModelInst506,kInstBones506);
    const float turn=2.0f*kPi*static_cast<float>(ms%kPropTurnMs)/static_cast<float>(kPropTurnMs);
    for(int i=0;i<kPropBones;++i) {
        const float* b=p->bind[i];
        const float way=(i%2 ? -1.0f : 1.0f)*(b[12]>=0.0f ? 1.0f : -1.0f);
        const float c=std::cos(turn*way),s=std::sin(turn*way);
        float o[16];
        for(int x=0;x<4;++x){o[x]=c*b[x]+s*b[4+x];o[4+x]=-s*b[x]+c*b[4+x];o[8+x]=b[8+x];o[12+x]=b[12+x];}
        std::memcpy(bones+static_cast<std::size_t>(p->at[i])*kBoneStride+kBoneLocal506,o,64);
    }
}

bool PoseArsenalWings(unsigned char* v,float folded) noexcept {
    constexpr const wchar_t* names[]={L"m101_wing_neg",L"m101_wing_pos"};
    const unsigned char* inst=v+kModelInst506;
    unsigned char* records[2];float binds[2][16];
    for(int i=0;i<2;++i) {
        records[i]=BoneRecord506(inst,names[i]);
        if(!records[i] || !BoneBind506(inst,records[i],binds[i]))return false;
    }
    for(int i=0;i<2;++i) {
        const float* bind=binds[i];
        // The open bind stores the measured hinge turn in its x/y axes (salvo_model.py).
        const float angle=-folded*std::atan2(bind[1],bind[0]),c=std::cos(angle),s=std::sin(angle);
        float local[16];std::memcpy(local,bind,sizeof(local));
        for(int k=0;k<4;++k){local[k]=c*bind[k]+s*bind[4+k];local[4+k]=-s*bind[k]+c*bind[4+k];}
        std::memcpy(records[i]+kBoneLocal506,local,sizeof(local));
    }
    return true;
}

bool PoseArsenalRack(unsigned char* v,float extension) noexcept {
    const unsigned char* inst=v+kModelInst506;
    unsigned char* rec=BoneRecord506(inst,L"ab_dock");
    float local[16];
    if(!rec || !BoneBind506(inst,rec,local))return false;
    local[13]-=extension;
    std::memcpy(rec+kBoneLocal506,local,sizeof(local));
    return true;
}

// A unit direction to `goal`.
void Toward(const float* pos,const float* goal,float* out) noexcept {
    out[0]=goal[0]-pos[0];out[1]=goal[1]-pos[1];out[2]=goal[2]-pos[2];
    if(!Normalize(out)){out[0]=0;out[1]=0;out[2]=1;}
}

// Level flight (climbing or sinking toward `height`) along the horizontal `dir`.
void Level(const float* pos,const float* dir,float height,float* out) noexcept {
    float h[3]={dir[0],0,dir[2]};
    if(!Normalize(h)){h[0]=0;h[2]=1;}
    const float climb=Clamp((height-pos[1])/150.0f,-0.45f,0.6f);
    out[0]=h[0];out[1]=climb;out[2]=h[2];
    Normalize(out);
}

namespace {
const void* MotherVehicleOf(const Jet& j) noexcept {
    if(!j.drone.mother)return nullptr;
    for(const auto& o:jets)if(o.ref && o.ref.ctrl==j.drone.mother)return o.ref.obj;
    return nullptr;
}
const void* IntentionalObstacleTarget(const Jet& j) noexcept {
    const Kind& k=KindOf(j);
    if(j.phase==jetphase::Phase::recover)return MotherVehicleOf(j);
    if(k.weapon==Weapon::charge)return j.t.target;
    return nullptr;
}
void ClearTrackedObstacle(Motion& mo) noexcept {
    mo.obstUntil=0;mo.obstSide=0;mo.obstHull=false;mo.obstHasBox=false;
    mo.obstOwner=nullptr;mo.obstMode=obstacle::DetourMode::none;
}
}  // namespace

// The way the body went since the last frame against the commanded velocity (see kBlockedPart). Blocked,
// rigid hull impacts deflect immediately away from the obstacle (no wall-sliding along giant monster shells),
// while static map walls keep their wall recovery. Returns whether it was blocked or impacted this frame.
bool Sense(Jet& j,const float* pos,ULONGLONG ms) noexcept {
    Motion& mo=j.m;
    const ULONGLONG since=mo.prevAt ? ms-mo.prevAt : 0;
    const float moved[3]={pos[0]-mo.prevPos[0],pos[1]-mo.prevPos[1],pos[2]-mo.prevPos[2]};
    std::memcpy(mo.prevPos,pos,12);mo.prevAt=ms;
    // The game steps a frame at a time: a slow frame moves the body no more than 1/60 s of the way.
    const float wall=static_cast<float>(since)*0.001f,s=Len(mo.vel),dt=wall<1.0f/60.0f ? wall : 1.0f/60.0f;
    if(since)mo.real+=(Len(moved)/(static_cast<float>(since)*0.001f)-mo.real)*0.1f;

    // Immediate rigid hull contact from the physics solver (JetBodyStep / fixedwing::Couple or DetectRotorImpact):
    // never wait 250 ms and never slide tangentially along the hull.
    if(mo.impactPending) {
        mo.impactPending=false;
        mo.blockedFor=0;
        const float outN[3]={mo.impactNormal[0],mo.impactNormal[1],mo.impactNormal[2]};
        const float closing=mo.impactClosing;
        const auto& kind=KindOf(j);
        const float clear=GroundClearance(pos);
        const bool locked=j.sortie.locked && !j.sortie.done;
        if(kind.flight==FlightModel::wing && kind.weapon!=Weapon::charge && !locked) {
            const void* ignoreTarget=IntentionalObstacleTarget(j);
            obstacle::ImpactEscape(mo.escape,outN,mo.vel,pos,clear==kNoGround ? 1e9f : clear,ms,
                [&](const float* heading) noexcept {
                    constexpr float reach=obstacle::kProbe;
                    float end[3],hit[3];
                    for(int i=0;i<3;++i)end[i]=pos[i]+heading[i]*reach;
                    const float hull=AircraftObstacleRay(pos,end,j.Vehicle(),ignoreTarget,hit);
                    const float map=MapRay(pos,end,hit);
                    return std::fmin(map<0.0f ? reach : map,hull<0.0f ? reach : hull);
                });
            float curSpeed=Len(mo.vel);
            if(curSpeed<kind.minSpeed)curSpeed=kind.minSpeed;
            float d[3]={mo.vel[0],mo.vel[1],mo.vel[2]};
            if(!Normalize(d) || Dot(d,outN)<0.25f) {
                for(int i=0;i<3;++i)d[i]=mo.escape.direction[i];
                Normalize(d);
            }
            for(int i=0;i<3;++i)mo.vel[i]=d[i]*curSpeed;
            Log("JET v=%p hull impact (closing %.0f m/s): deflecting away along (%.2f,%.2f,%.2f) at %.0f m/s",
                j.Vehicle(),closing,mo.escape.direction[0],mo.escape.direction[1],mo.escape.direction[2],curSpeed);
            return true;
        }
        if(kind.flight==FlightModel::rotor && kind.weapon!=Weapon::charge) {
            for(int i=0;i<3;++i)mo.rotorEscapeDir[i]=outN[i];
            mo.rotorEscapeUntil=ms+1500u;
            Log("JET v=%p rotor hull impact (closing %.0f m/s): pulling away along (%.2f,%.2f,%.2f)",
                j.Vehicle(),closing,outN[0],outN[1],outN[2]);
            return true;
        }
        return true;
    }

    if(!since || !mo.ready || s<1.0f)return false;
    const float dir[3]={mo.vel[0]/s,mo.vel[1]/s,mo.vel[2]/s};
    if(Dot(moved,dir)>=s*dt*kBlockedPart){mo.blockedFor=0;return false;}
    mo.blockedFor+=since;
    if(mo.blockedFor<kBlockedMs)return false;
    mo.blockedFor=0;
    float n[3]={dir[0]*s-moved[0]/dt,0.0f,dir[2]*s-moved[2]/dt};
    if(Len(n)<s*0.3f || !Normalize(n))return false;   // held from below or above: Guard's
    const float clear=GroundClearance(pos);
    const bool jet=JetNear(j,pos,ms);
    const bool airborne=clear==kNoGround || clear>kWallGround;
    const auto& kind=KindOf(j);
    const bool locked=j.sortie.locked && !j.sortie.done;
    const bool stalled=mo.real>=0 && mo.real<s*0.5f;
    const void* ignoreTarget=IntentionalObstacleTarget(j);
    const auto route=obstacle::Route(mo.escape,pos,ms,clear,stalled,j.role==Role::drone);
    const bool recover=airborne && (!jet || stalled) && !locked && kind.flight==FlightModel::wing && kind.weapon!=Weapon::charge &&
        obstacle::Blocked(mo.escape,n,ms,[&](const float* heading,float& hull) noexcept {
            constexpr float reach=obstacle::kProbe;
            float end[3],hit[3];
            for(int i=0;i<3;++i)end[i]=pos[i]+heading[i]*reach;
#if defined(EDF6VehicleCrew_EXPORTS)
            float norm[3]{};
            std::uint32_t body=0;
            const float map=MapRayBody(pos,end,hit,norm,&body);
            obstacle::HullHit hh{};
            hull=AircraftObstacleRayExWithMap(pos,end,j.Vehicle(),ignoreTarget,map,hit,norm,body,&hh);
#else
            hull=AircraftObstacleRay(pos,end,j.Vehicle(),ignoreTarget,hit);
            const float map=MapRay(pos,end,hit);
#endif
            const float open=std::fmin(map<0 ? reach : map,hull<0 ? reach : hull);
            if(route==obstacle::Exit::shallow && heading[1]<0 && open>=reach) {
                // Require a clear strip below the route as well as a
                // measured floor under the exit. Guard still runs every step.
                const float low[3]={pos[0],pos[1]-kMinAlt,pos[2]};
                const float out[3]={end[0],end[1]-kMinAlt,end[2]};
#if defined(EDF6VehicleCrew_EXPORTS)
                std::uint32_t lowBody=0;
                const float lowMap=MapRayBody(low,out,hit,norm,&lowBody);
                if(lowMap>=0 || AircraftObstacleRayExWithMap(low,out,j.Vehicle(),ignoreTarget,lowMap,hit,norm,lowBody,&hh)>=0 ||
                   !(GroundClearance(end)>=2*kMinAlt))return 0.f;
#else
                if(MapRay(low,out,hit)>=0 || AircraftObstacleRay(low,out,j.Vehicle(),ignoreTarget,hit)>=0 ||
                   !(GroundClearance(end)>=2*kMinAlt))return 0.f;
#endif
            }
            return open;
        },stalled,route,pos);
    if(recover) {
        // Like WallSlide, shed only the blocked component. Repeatedly
        // commanding upward velocity into the underside of a carrier
        // holds the craft against it even with the way below clear.
        if(mo.escape.direction[1]<0 && mo.vel[1]>0 && moved[1]<=0.3f*dt*mo.vel[1])
            mo.vel[1]=Clamp(moved[1]/dt,0.0f,mo.vel[1]);
        if(Cfg().debug && ms+2500==mo.escape.until)
            Log("JET v=%p repeated flight block at (%.0f,%.0f,%.0f), steering %s",j.Vehicle(),pos[0],pos[1],pos[2],
                mo.escape.shallow ? "shallow exit" : mo.escape.direction[1]<0 ? "below overhang" : "clear");
        return true;
    }
    // Against a monster / moving hull (fallback path when solver readback is absent, e.g. offline sim):
    // never bake a moving ship into a static learned wall and never wall-slide along it; peel off outward at once.
    bool nearHull=mo.obstUntil && mo.obstHull;
    if(!nearHull && airborne) {
        const float aheadEnd[3]={pos[0]+dir[0]*65.0f,pos[1]+dir[1]*65.0f,pos[2]+dir[2]*65.0f};
        float hullPt[3]{};
        nearHull=AircraftObstacleRay(pos,aheadEnd,j.Vehicle(),ignoreTarget,hullPt)>=0.0f;
    }
    if(nearHull && airborne && !locked && kind.flight==FlightModel::wing && kind.weapon!=Weapon::charge) {
        const float outN[3]={-n[0],0.0f,-n[2]};
        obstacle::ImpactEscape(mo.escape,outN,mo.vel,pos,clear==kNoGround ? 1e9f : clear,ms,
            [&](const float* heading) noexcept {
                constexpr float reach=obstacle::kProbe;
                float end[3],hit[3];
                for(int i=0;i<3;++i)end[i]=pos[i]+heading[i]*reach;
#if defined(EDF6VehicleCrew_EXPORTS)
                float norm[3]{};
                std::uint32_t body=0;
                const float map=MapRayBody(pos,end,hit,norm,&body);
                obstacle::HullHit hh{};
                const float hull=AircraftObstacleRayExWithMap(pos,end,j.Vehicle(),ignoreTarget,map,hit,norm,body,&hh);
#else
                const float hull=AircraftObstacleRay(pos,end,j.Vehicle(),ignoreTarget,hit);
                const float map=MapRay(pos,end,hit);
#endif
                return std::fmin(map<0.0f ? reach : map,hull<0.0f ? reach : hull);
            });
        const float kept=Clamp(s*0.8f,kind.minSpeed,s);
        for(int i=0;i<3;++i)mo.vel[i]=mo.escape.direction[i]*kept;
        Log("JET v=%p blocked by hull (%.0f of %.0f m/s): escaping outward at %.0f",j.Vehicle(),Dot(moved,dir)/dt,s,kept);
        return true;
    }
    if(nearHull && kind.flight==FlightModel::rotor && kind.weapon!=Weapon::charge) {
        mo.rotorEscapeDir[0]=-n[0];mo.rotorEscapeDir[1]=0.15f;mo.rotorEscapeDir[2]=-n[2];
        Normalize(mo.rotorEscapeDir);
        mo.rotorEscapeUntil=ms+1500u;
        return true;
    }
    if(!jet && airborne && !nearHull)LearnWall(pos,n,ms);
    // n: the part of the commanded velocity the body did not make, the wall's normal into it; turned toward the jet.
    const float toward[3]={-n[0],0.0f,-n[2]};
    float slide[3];airbound::WallSlide(dir,toward,slide);
    // Along it at the speed the body kept (at least the least it flies at), not at the commanded speed:
    // a jump to that sideways is the snap that slid the body flank first.
    const float kept=Clamp(Dot(moved,slide)/dt,KindOf(j).minSpeed,s);
    for(int i=0;i<3;++i)mo.vel[i]=slide[i]*kept;
    Log("JET v=%p blocked (%.0f of %.0f m/s)%s: turned along it at %.0f",j.Vehicle(),Dot(moved,dir)/dt,s,jet ? " by a jet" : "",kept);
    return true;
}

// A wall within `range` ahead of `pos`: its soft edge, or one learned.
bool NearWall(const Jet& j,const float* pos,float range,ULONGLONG ms) noexcept {
    if(airbound::Depth(JetSoftBox(j),pos)<range)return true;
    for(const auto& w:learned)if(Holds(w,pos,ms) && Gap(w,pos)<range)return true;
    return false;
}

// What stands on its track ahead (the user, 2026-10-05: "飞机会撞楼"). Guard's two rays look straight down (under it
// now and kLookAhead s on), so a building between them was never seen, and one the far ray saw was forgotten the next
// frame as the probe went past it: the jets flew into buildings and slid along them (Sense). Ahead sweeps its track
// kMinAlt under it out to a pull-up's time (kReact, the roll to lift, the climb's turn s / (maxG g); kSweepMin to
// kSweepMax s) in kSweepSlots stretches, kSweepPerFrame a frame (a whole sweep every 3 frames: 2 rays a jet a frame);
// a stretch that hits something has its top found and kept as the obstacle, the highest one, until the jet is past it,
// it lies kObstOff to the side of its track while it is not turning off it (a building it only grazed; turning off, the
// turn itself takes it off the track, and dropping it then turned the jet back onto it), or the sweep's time and
// kObstKeepMs more is up. The top: a ray down from kRoofProbe over the jet (or the hit) onto a point kObstIn on along
// the stretch from the hit and kObstSink under it, its first hit (a roof); none, it starts inside something taller
// still, taken as that tall. (A ray down from the point itself, inside the building, found the street under it; one
// onto a point level with a hit on the ground, or past a corner it grazed, missed and made a 400 m wall of nothing:
// the offline flight test, tools/jet_obstacle_sim.cpp, pulled strafing dives out at 117 m instead of 65.)
constexpr int kSweepSlots=6,kSweepPerFrame=2;
constexpr float kSweepMin=3.5f,kSweepMax=9.0f,kObstIn=0.5f,kObstSink=1.0f,kRoofProbe=400.0f,kObstOff=40.0f;
constexpr ULONGLONG kObstKeepMs=2000,kHullKeepMs=750;
// Guard over it: kObstMargin times the slope to its top, kObstSteep (the sine) at most. When the climb it needs is more
// than kClimbShare of what a pull-up at its g gets it in that distance (Unclimbable: a 45 deg rule sent a jet at a
// 400 m tower 600 m out up its face), it turns off as well, kAsideAngle off the line to it, to the side (picked once,
// when it is found: TurnSide) whose ray at its height reaches further past it (kAsideBeyond).
constexpr float kObstMargin=1.3f,kObstSteep=0.9f,kClimbShare=0.8f,kAsideAngle=0.6f,kAsideBeyond=150.0f;

// Whether `rise` is more than it climbs in `d` (horizontal) on a pull-up at its g: the arc of radius s^2 / ((maxG - 1) g)
// rises r - sqrt(r^2 - d^2) in d (straight up past a quarter turn), kClimbShare of that.
bool Unclimbable(const Jet& j,float rise,float d) noexcept {
    const Kind& k=KindOf(j);
    const float s=Len(j.m.vel),r=s*s/(std::fmax(k.maxG-1.0f,0.5f)*kG);
    const float most=d<r ? r-std::sqrt(r*r-d*d) : d;
    return rise>most*kClimbShare;
}

// `dir` (level, unit) turned `side` (+1 / -1) by kAsideAngle.
void Turned(const float* dir,float side,float* out) noexcept {
    const float c=std::cos(kAsideAngle),s=std::sin(kAsideAngle)*side;
    out[0]=dir[0]*c+dir[2]*s;out[1]=0.0f;out[2]=dir[2]*c-dir[0]*s;
}

std::int8_t TurnSide(const Jet& j,const float* pos,const float* at) noexcept {
    float to[3]={at[0]-pos[0],0.0f,at[2]-pos[2]};
    const float reach=Len(to)+kAsideBeyond;
    if(!Normalize(to))return 1;
    const void* ignoreTarget=IntentionalObstacleTarget(j);
    float room[2];
    for(int i=0;i<2;++i) {
        float way[3];Turned(to,i ? -1.0f : 1.0f,way);
        const float end[3]={pos[0]+way[0]*reach,pos[1],pos[2]+way[2]*reach};
        float hit[3];
#if defined(EDF6VehicleCrew_EXPORTS)
        float norm[3]{};
        std::uint32_t body=0;
        const float map=MapRayBody(pos,end,hit,norm,&body);
        obstacle::HullHit hh{};
        const float hull=AircraftObstacleRayExWithMap(pos,end,j.Vehicle(),ignoreTarget,map,hit,norm,body,&hh);
#else
        const float map=MapRay(pos,end,hit),hull=AircraftObstacleRay(pos,end,j.Vehicle(),ignoreTarget,hit);
#endif
        room[i]=std::fmin(map<0.0f ? reach : map,hull<0.0f ? reach : hull);
    }
    return room[1]>room[0] ? -1 : 1;
}

namespace {
// Merges or refreshes a detected obstacle (hull or static building) into Jet::Motion without discarding closer hits
// or letting a tracked giant hull's TTL expire mid-approach.
void RecordObstacle(Jet& j,const float* pos,const float* hitPt,float top,bool isHull,const obstacle::HullHit* hull,
                    float span,ULONGLONG ms) noexcept {
    Motion& mo=j.m;
    if(isHull) {
        const bool hasBox=hull && hull->hasBox && obstacle::ValidBox(hull->box);
        const float effTop=hasBox && hull->box[4]>top ? hull->box[4] : top;
        const bool same=mo.obstUntil && mo.obstHull &&
                        ((hull && hull->owner && hull->owner==mo.obstOwner) ||
                         (mo.obstHasBox && hasBox && obstacle::BoxesNear(mo.obstBox,hull->box,35.0f)) ||
                         HorizDist(mo.obstAt,hitPt)<55.0f);
        const bool closer=!mo.obstUntil || HorizDist(pos,hitPt)+15.0f<HorizDist(pos,mo.obstAt);
        if(!same && !closer && effTop<=mo.obstTop)return;
        if(!same){mo.obstMode=obstacle::DetourMode::none;mo.obstSide=0;}
        if(Cfg().debug && (!mo.obstUntil || !same || effTop>mo.obstTop+10.0f))
            Log("JET v=%p hull ahead: y %.0f..%.0f (%.0f over it), %.0f m out%s",j.Vehicle(),
                hasBox ? hull->box[1] : hitPt[1],effTop,effTop-pos[1],HorizDist(pos,hitPt),hasBox ? " [box]" : "");
        mo.obstTop=effTop;
        std::memcpy(mo.obstAt,hitPt,12);
        mo.obstHull=true;
        mo.obstOwner=hull ? hull->owner : nullptr;
        mo.obstHasBox=hasBox;
        if(hasBox)std::memcpy(mo.obstBox,hull->box,sizeof(mo.obstBox));
        mo.obstUntil=ms+kHullKeepMs;
        return;
    }
    if(mo.obstUntil && mo.obstHull && HorizDist(pos,hitPt)+20.0f>=HorizDist(pos,mo.obstAt))return;
    const bool same=mo.obstUntil && !mo.obstHull && HorizDist(mo.obstAt,hitPt)<35.0f;
    const bool taller=!mo.obstUntil || top>mo.obstTop;
    const bool closerReal=mo.obstUntil && !mo.obstHull && top>pos[1]-kMinAlt &&
                          HorizDist(pos,hitPt)+25.0f<HorizDist(pos,mo.obstAt);
    if(!same && !taller && !closerReal)return;
    if(!same && mo.obstHull){mo.obstMode=obstacle::DetourMode::none;mo.obstSide=0;}
    const float prevTop=mo.obstTop;
    const float nextTop=same ? std::fmax(prevTop,top) : top;
    if(Cfg().debug && (!mo.obstUntil || nextTop>prevTop+10.0f))
        Log("JET v=%p obstacle ahead: top y=%.0f (%.0f over it), %.0f m out",j.Vehicle(),nextTop,nextTop-pos[1],HorizDist(pos,hitPt));
    mo.obstTop=nextTop;
    if(!same || top>prevTop || HorizDist(pos,hitPt)+15.0f<HorizDist(pos,mo.obstAt))std::memcpy(mo.obstAt,hitPt,12);
    mo.obstHull=false;
    mo.obstHasBox=false;
    mo.obstOwner=nullptr;
    mo.obstUntil=ms+static_cast<ULONGLONG>(span*1000.0f)+kObstKeepMs;
}

void ProbeTrackSegment(Jet& j,const float* pos,const float* dir,const float* a,const float* b,const void* ignoreTarget,
                       bool checkMap,float span,ULONGLONG ms) noexcept {
    float hit[3]{};
    const float low=checkMap ? MapRay(a,b,hit) : -1.0f;
    const float head[3]={a[0],a[1]+kMinAlt,a[2]},tail[3]={b[0],b[1]+kMinAlt,b[2]};
    obstacle::HullHit hullHit{};
    const float obstructed=AircraftObstacleRayEx(head,tail,j.Vehicle(),ignoreTarget,&hullHit);
    const bool movingHull=obstructed>=0.0f && (low<0.0f || obstructed<=low);
    if(movingHull) {
        float top=hullHit.point[1]+kMinAlt;
        if(hullHit.hasBox && obstacle::ValidBox(hullHit.box)) {
            top=hullHit.box[4];
        } else {
            float seg[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
            if(!Normalize(seg))std::memcpy(seg,dir,12);
            const float in[3]={hullHit.point[0]+seg[0]*5.0f,hullHit.point[1]+seg[1]*5.0f-kObstSink,hullHit.point[2]+seg[2]*5.0f};
            const float from[3]={in[0],(pos[1]>hullHit.point[1] ? pos[1] : hullHit.point[1])+kRoofProbe,in[2]};
            float roof[3]{};
            if(AircraftObstacleRay(from,in,j.Vehicle(),ignoreTarget,roof)>=0.0f)top=roof[1];
        }
        RecordObstacle(j,pos,hullHit.point,top,true,&hullHit,span,ms);
        return;
    }
    if(low<0.0f)return;
    float seg[3]={b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    if(!Normalize(seg))std::memcpy(seg,dir,12);
    const float in[3]={hit[0]+seg[0]*kObstIn,hit[1]+seg[1]*kObstIn-kObstSink,hit[2]+seg[2]*kObstIn};
    const float from[3]={in[0],(pos[1]>hit[1] ? pos[1] : hit[1])+kRoofProbe,in[2]};
    float roof[3]{};
    const float top=MapRay(from,in,roof)>=0.0f ? roof[1] : from[1];
    RecordObstacle(j,pos,hit,top,false,nullptr,span,ms);
}
}  // namespace

void Ahead(Jet& j,const float* pos,ULONGLONG ms) noexcept {
    Motion& mo=j.m;
    const Kind& k=KindOf(j);
    const float s=Len(mo.vel);
    const float craftR=flightplan::Radius(j.trafficSize);
    float dir[3]={mo.vel[0],0.0f,mo.vel[2]};
    const bool moving=s>=1.0f && Normalize(dir);
    if(mo.obstUntil) {
        if(ms>mo.obstUntil || !moving) {
            ClearTrackedObstacle(mo);
        } else if(mo.obstHasBox) {
            if(!obstacle::BoxStillRelevant(pos,mo.vel,mo.obstBox,craftR,mo.obstMode!=obstacle::DetourMode::none))
                ClearTrackedObstacle(mo);
        } else {
            const float to[3]={mo.obstAt[0]-pos[0],0.0f,mo.obstAt[2]-pos[2]};
            const float along=to[0]*dir[0]+to[2]*dir[2],off=std::fabs(to[0]*dir[2]-to[2]*dir[0]);
            const float offLimit=kObstOff+(along>0.0f ? along*0.12f : 0.0f);
            if(along<-craftR || (off>offLimit && !mo.obstSide))ClearTrackedObstacle(mo);
        }
    }
    if(!moving)return;
    const void* ignoreTarget=IntentionalObstacleTarget(j);
    const float span=Clamp(kReact+RollToLift(j)/k.roll+s/(k.maxG*kG)+1.2f,kSweepMin,kSweepMax);

    // 1. Always scan the near centerline segment every frame so sudden hulls or curved turns are caught immediately.
    const float nearT=span*0.35f;
    const float nearA[3]={pos[0],pos[1]-kMinAlt,pos[2]};
    const float nearB[3]={pos[0]+mo.vel[0]*nearT,pos[1]+mo.vel[1]*nearT-kMinAlt,pos[2]+mo.vel[2]*nearT};
    ProbeTrackSegment(j,pos,dir,nearA,nearB,ignoreTarget,true,span,ms);

    // 2. Scan the far centerline stretch across 2 alternating halves (full lookahead refreshed every 2 frames).
    const int farSlot=mo.sweep%2;
    const float t0=span*(0.35f+0.325f*static_cast<float>(farSlot));
    const float t1=span*(0.675f+0.325f*static_cast<float>(farSlot));
    const float farA[3]={pos[0]+mo.vel[0]*t0,pos[1]+mo.vel[1]*t0-kMinAlt,pos[2]+mo.vel[2]*t0};
    const float farB[3]={pos[0]+mo.vel[0]*t1,pos[1]+mo.vel[1]*t1-kMinAlt,pos[2]+mo.vel[2]*t1};
    ProbeTrackSegment(j,pos,dir,farA,farB,ignoreTarget,true,span,ms);

    // 3. Scan the craft's 3D width/height envelope (left wingtip, right wingtip, top, bottom)
    //    so wide hulls and building edges barely off centerline never clip a wing or tail.
    const float right[3]={dir[2],0.0f,-dir[0]};
    const float wingHalf=std::fmax(craftR*0.7f,10.0f);
    const float vertHalf=Clamp(wingHalf*0.45f,6.0f,18.0f);
    const int envSlot=mo.sweep%4;
    float ox=0.0f,oy=0.0f,oz=0.0f;
    bool envMap=false;
    float envT=span*0.75f;
    if(envSlot==0){ox=-right[0]*wingHalf;oz=-right[2]*wingHalf;envMap=true;}
    else if(envSlot==1){ox=right[0]*wingHalf;oz=right[2]*wingHalf;envMap=true;}
    else if(envSlot==2){oy=vertHalf;envT=span*0.65f;}
    else {oy=-vertHalf;envT=span*0.65f;}
    const float envA[3]={pos[0]+ox,pos[1]+oy-kMinAlt,pos[2]+oz};
    const float envB[3]={pos[0]+ox+mo.vel[0]*envT,pos[1]+oy+mo.vel[1]*envT-kMinAlt,pos[2]+oz+mo.vel[2]*envT};
    ProbeTrackSegment(j,pos,dir,envA,envB,ignoreTarget,envMap,span,ms);
    ++mo.sweep;

    // For static point-only buildings, pick a turn side once it becomes unclimbable.
    if(mo.obstUntil && !mo.obstHasBox && !mo.obstSide && Unclimbable(j,mo.obstTop+kMinAlt-pos[1],HorizDist(pos,mo.obstAt)))
        mo.obstSide=TurnSide(j,pos,mo.obstAt);
}

// What PredictPullOut needs of jet `j` now: its speed and dive, the g and thrust its stores leave it (JetSteer's
// Burden), the roll its lift is from up (RollToLift) and the attitude's gain and rate, kPullReact.
// kPullReact: s before the pull the prediction allows. Guard and Strike's dive turn `want` up the frame they see it and
// JetSteer lifts along the body's up as it is (the roll is in the prediction itself); this is the body's attitude
// catching up (kAttGain) and a margin. (kReact, 1 s, stays the look-ahead's: Ahead, the walls.)
constexpr float kPullReact=0.3f;
PullOutIn PullOutFor(const Jet& j,const Kind& k) noexcept {
    const float s=Len(j.m.vel),mass=j.flightSolver.Load(j.burden.mass);
    const float top=j.m.top>0.0f ? j.m.top : k.attack*1.3f;
    return PullOutIn{s,s>1.0f ? Clamp(-j.m.vel[1]/s,0.0f,1.0f) : 0.0f,k.maxG/mass,RollToLift(j),k.roll,kAttGain,kPullReact,
                     k.thrust/mass,top<kBodyTop ? top : kBodyTop,kG};
}

// The soft edge (airbound.h, the user 2026-10-06: a small edge before the edge; past it the jet comes back, and as a rule
// it never crosses it). The walls at the play edge only turned a jet off from a turn's reach out with a push that
// started at a fifth of its way (TurnOff), and only past the play edge itself did coming back come first: a jet chasing a
// target out there, or crank / extend running out at full speed, was pulled back out by its want each frame it was not
// pushed, and flew on to the edge. Now the turn back starts where the turn would end on the soft line (KeepIn: its
// radius at its g, the roll into it), and past the line it flies in, level, until airbound::kBackDepth inside.
// Before its turn bites it has kReact s, and a quarter roll at its roll rate (SoftEdge's `react`).
// The turn it flies is not the one at maxG: past the g its thrust holds (1 + thrust / kTurnBleed) it slows (JetSteer), and
// banking into it takes the turn's first part. The offline flight test (jet_obstacle_sim --edge-suite) measured a strike
// jet's half circle some 30% wider than at its 5 g: the radius is taken at the g it holds, times kTurnWide.
constexpr float kTurnWide=1.15f;
// m: the radius of its level turn at `speed`.
// A call's jet made in the air (ActivateSupportAircraft): flying along `nose` at the cruise its stores let it hold
// (HeldSpeed, as JetSteer flies it). Made at the clean cruise, a missile rain's interceptor (its stores' drag share 0.88:
// its pass's 155 m/s held as 113) came in at 220 m/s and slowed for 4 s, its turn on a stock map's arrival wider than
// the ground, and the soft edge banked it 50-85 deg off its lane (2026-11-27 log).
void AirborneStart(Jet& j,const Kind& k,const float* nose) noexcept {
    const float cruise=HeldSpeed(j.burden,k.cruise);
    for(int i=0;i<3;++i)j.m.vel[i]=nose[i]*cruise;
}

float TurnRadiusOf(const Kind& k,float mass,float speed) noexcept {
    float g=1.0f+k.thrust/kTurnBleed;
    if(g>k.maxG)g=k.maxG;
    g/=mass>1.0f ? mass : 1.0f;
    return airbound::TurnRadius(speed,std::sqrt(g*g>1.0f ? g*g-1.0f : 0.25f))*kTurnWide;
}

// m/s: the most a wing flies inside a play area too small for its turns at its attack speed (a stock map's ground,
// some 1.5 km a side: a 245 m/s fighter's turn is 2.9 km across): the speed whose turn's radius is kTightShare of the
// area's half size, so it turns back inside the ground (at least kTightLeast times its least speed). Its attack speed
// where the area holds that.
constexpr float kTightShare=0.3f,kTightLeast=1.15f;
float TightSpeed(const Kind& k,float half) noexcept {
    float g=1.0f+k.thrust/kTurnBleed;
    if(g>k.maxG)g=k.maxG;
    const float lat=std::sqrt(g*g>1.0f ? g*g-1.0f : 0.25f);
    const float s=std::sqrt(kTightShare*half*lat*airbound::kGrav/kTurnWide);
    return Clamp(s,k.minSpeed*kTightLeast,k.attack);
}

airbound::Box JetSoftBox(const Jet& j,float* band) noexcept {
    const Kind& k=KindOf(j);
    const airbound::Box play=PlayBox();   // mapbounds.h: the ground's walls
    const float half=airbound::HalfOf(play);
    const float reach=k.flight==FlightModel::rotor ? k.attack*k.attack/(4.0f*(k.brake>1.0f ? k.brake : 1.0f))
                                                   : TurnRadiusOf(k,1.0f,TightSpeed(k,half));
    const float b=airbound::Band(reach,Cfg().airSoftTurns,Cfg().airSoftEdge,half);
    if(band)*band=b;
    return airbound::Inset(play,b);
}

const float* SoftAnchor(const Jet& j,const float* anchor,float* room) noexcept {
    const Kind& k=KindOf(j);
    const float circle=k.patrol+k.patrolStep*static_cast<float>(j.wing%kPatrolRings);
    std::memcpy(room,anchor,12);
    return airbound::ClampIn(JetSoftBox(j),room,circle) ? room : anchor;
}

namespace {
// The horizontal soft edge and the soft ceiling (CeilingY less kCeilingGap less ini AirSoftCeil): `want` turned so its
// turn back (or its push over) ends on them. Logged as it goes past the soft line and as it is back inside.
void SoftEdge(Jet& j,const float* pos,float* want,ULONGLONG ms) noexcept {
    const Kind& k=KindOf(j);
    const float s=std::sqrt(j.m.vel[0]*j.m.vel[0]+j.m.vel[2]*j.m.vel[2]),s3=Len(j.m.vel);
    const float r=TurnRadiusOf(k,j.flightSolver.Load(j.burden.mass),s);
    const float react=kReact+0.5f*kPi*0.5f/(k.roll>0.1f ? k.roll : 0.1f);
    float band=0.0f;
    const airbound::Box own=JetSoftBox(j,&band);
    // Made past it (a call's arrival from off the map, a sortie on its pass's line or not), it is arriving: held in its
    // arrival box (airbound.h ArriveBox), drawn in after it, until that is its soft box. Taken as one that had flown out
    // past it, it was turned "back in first" on its first frame, levelled and, past two sides, flown round in circles at
    // the edge (2026-11-27 log: gun runs 13 s, a missile rain 29 s round its target 117 m inside the third side).
    if(!j.m.edgeSeen) {
        j.m.edgeSeen=true;
        j.m.arriving=!airbound::Inside(own,pos);
        if(j.m.arriving) {
            j.m.arrive=airbound::ArriveBox(own,pos);
            Log("JET v=%p arriving from past its soft edge at (%.0f,%.0f): soft x %.0f..%.0f z %.0f..%.0f, band %.0f; held in "
                "x %.0f..%.0f z %.0f..%.0f, drawn in after it",j.Vehicle(),pos[0],pos[2],own.lo[0],own.hi[0],own.lo[1],own.hi[1],band,
                j.m.arrive.lo[0],j.m.arrive.hi[0],j.m.arrive.lo[1],j.m.arrive.hi[1]);
        }
    }
    if(j.m.arriving && airbound::Arrive(own,j.m.arrive,pos)) {
        j.m.arriving=false;j.m.edgeBack=false;j.m.edgeTurn=0;
        Log("JET v=%p arrived inside its soft edge at (%.0f,%.0f), %llu ms after it was made: held by it from here",j.Vehicle(),
            pos[0],pos[2],static_cast<unsigned long long>(ms-j.bornAt));
    }
    const airbound::Box soft=j.m.arriving ? j.m.arrive : own;
    const bool was=j.m.edgeBack;
    // A gun dive at a point on the ground inside the soft box keeps its line: it ends at that point (Strike pulls out
    // gunClose short of it), and the band past the soft line holds its turn's reach (JetSoftBox), so the pull-out turns
    // back inside the play edge as any turn there does. Bent by the edge (eased off outward, or levelled flying back in)
    // the nose never came onto the lead: on a stock map (soft box +-960 m, the target's whole run within the edge's ease)
    // three called multirole jets dived 64 times in 4 minutes with the nose 15-60 deg off it and fired no gun (2026-10-09
    // log). The edge's state still follows the jet (KeepIn on a copy); the pull-out is the edge's again.
    // A ferry on its line (the paratroop plane, ferry_line.h) keeps it too: the line was planned from off the map, through
    // the drop point to off the map, each end past the ground's edge with room to turn round inside the physical square
    // (support_entry.h PassEnd); the soft edge 600 m inside the area turned it back the moment it was made (2026-10-10
    // 13:17:21) and round over the map after its pass.
    // Withdrawing (SoftEdgeHolds), it is not held either: it flies off the map along Away's way out and is reaped out
    // there (Away). Held in, a player in the middle of a stock map's ground (soft box +-750 m) was never kWithdrawNear
    // away from it: it flew round inside under RTB for the rest of the mission (tools/jet_obstacle_sim --withdraw-suite).
    float kept[3]={want[0],want[1],want[2]};
    const bool dive=j.mode==Mode::dive && j.t.target && !j.t.flyer && airbound::Depth(soft,j.t.aim)>=0.0f;
    // A sortie's straight pass on its line keeps it as a ferry does (StraightSortie: planned from off the map down its
    // line and off it again, never round): at its attack speed now (Wing) the edge's turn back reaches far enough in to
    // bend a strafe whose line ends near the soft line.
    const bool line=j.phase==jetphase::Phase::ferry || (StraightSortie(j) && !j.sortie.done);   // (withdrawing it is no ferry: jet_logic.h)
    const bool leaving=!SoftEdgeHolds(j);
    airbound::KeepIn(soft,pos,j.m.vel,r,react,dive || line || leaving ? kept : want,&j.m.edgeBack,&j.m.edgeTurn);
    if(j.m.edgeBack!=was && !line && !leaving)
        Log("JET v=%p %s the soft edge at (%.0f,%.0f): soft x %.0f..%.0f z %.0f..%.0f, band %.0f, %.0f m/s%s",j.Vehicle(),
            was ? "back inside" : "past",pos[0],pos[2],soft.lo[0],soft.hi[0],soft.lo[1],soft.hi[1],band,s,
            was ? "" : j.m.arriving ? ": back in first (arriving: the box it came in by)" : ": back in first");
    // Over the top it pushes over: its lift down at most kNegG, gravity with it (JetSteer), a radius of s^2 / ((1 + kNegG) g).
    const float top=CeilingY()-kCeilingGap-Cfg().airSoftCeil;
    airbound::CapClimb(pos[1],j.m.vel[1],s3,top,airbound::TurnRadius(s3,1.0f+kNegG)*kTurnWide,react,0.15f,want);
}
}  // namespace

// Keeps `want` off the walls and the ground and under the ceiling. The ground is the highest under it now and
// kLookAhead seconds along its track; sinking, the lowest it gets is where a maxG pull-out started
// kReact seconds from now bottoms out (so a dive runs down to kMinAlt instead of pulling up 100 m early);
// climbing, the ceiling is checked kLookAhead seconds out.
void Guard(Jet& j,const float* pos,float clear,float* want,ULONGLONG ms) noexcept {
    const Kind& k=KindOf(j);
    const float s=Len(j.m.vel);
    const float ahead[3]={pos[0]+j.m.vel[0]*kLookAhead,pos[1]+j.m.vel[1]*kLookAhead,pos[2]+j.m.vel[2]*kLookAhead};
    const float probe[3]={ahead[0],pos[1]>ahead[1] ? pos[1] : ahead[1],ahead[2]};
    const float here=clear,there=GroundClearance(probe);
    // Neither ray finding ground (past the map's terrain) left it no floor at all: an interceptor rolled over
    // there and flew on to -1100 (2026-10-04). It keeps the surface it last saw under it then.
    const float seen=j.m.groundSeen ? j.m.groundY : -1e9f;
    const float lowest=there!=kNoGround ? probe[1]-there : seen;
    const float terrainFloor=here!=kNoGround && pos[1]-here>lowest ? pos[1]-here : lowest;
    float floorY=terrainFloor;
    const float top=CeilingY()-kCeilingGap;

    // A building (or a ridge) or 3D giant hull Ahead found on its track:
    // On its planned strafe / bomb leg (Sortie::locked, jet_sortie.cpp PlanRun) the map's buildings and ridges on its lane
    // are under its planned floor already: they neither turn it aside nor lift it off the line before its end (the user,
    // 2026-11-30: 「投弹没完成就往天上避让了」). A body in the way (an aircraft, a giant: obstHull) still avoids it.
    const bool locked=j.sortie.locked && !j.sortie.done;
    const bool obstacle=j.m.obstUntil && (!locked || j.m.obstHull);
    float rise=0.0f,toObst=0.0f;
    obstacle::BoxAvoidPlan boxPlan{};
    if(obstacle && j.m.obstHasBox) {
        const float craftR=flightplan::Radius(j.trafficSize);
        const float turnR=TurnRadiusOf(k,j.flightSolver.Load(j.burden.mass),std::fmax(s,k.minSpeed));
        const void* ignoreTarget=IntentionalObstacleTarget(j);
        boxPlan=obstacle::PlanBoxAvoid(pos,j.m.vel,want,j.m.obstBox,craftR,turnR,terrainFloor,top,kMinAlt,
                                       j.m.obstMode,j.m.obstSide,
                                       [&](const float* unitDir,float reach) noexcept {
                                           const float end[3]={pos[0]+unitDir[0]*reach,pos[1]+unitDir[1]*reach,pos[2]+unitDir[2]*reach};
                                           float hit[3]{};
                                           const float map=MapRay(pos,end,hit);
                                           const float hull=AircraftObstacleRay(pos,end,j.Vehicle(),ignoreTarget,hit);
                                           return std::fmin(map<0.0f ? reach : map,hull<0.0f ? reach : hull);
                                       });
        j.m.obstMode=boxPlan.mode;
        if(boxPlan.mode==obstacle::DetourMode::side)j.m.obstSide=boxPlan.side;
        if(boxPlan.mode==obstacle::DetourMode::side) {
            std::memcpy(want,boxPlan.dir,12);
        } else if(boxPlan.mode==obstacle::DetourMode::under) {
            if(want[1]>boxPlan.dir[1]) {
                want[1]=boxPlan.dir[1];
                Normalize(want);
            }
        } else if(boxPlan.mode==obstacle::DetourMode::over) {
            const float overFloor=boxPlan.floorLift-kMinAlt;
            if(overFloor>floorY)floorY=overFloor;
            toObst=obstacle::Dist2PointToBox(pos,j.m.obstBox);
            rise=boxPlan.floorLift-pos[1];
        }
    } else if(obstacle) {
        toObst=HorizDist(pos,j.m.obstAt);
        rise=j.m.obstTop+kMinAlt-pos[1];
        float to[3]={j.m.obstAt[0]-pos[0],0.0f,j.m.obstAt[2]-pos[2]};
        const float h=std::sqrt(want[0]*want[0]+want[2]*want[2]);
        if(!locked && j.m.obstSide && Unclimbable(j,rise,toObst) && Normalize(to)) {
            float way[3];Turned(to,static_cast<float>(j.m.obstSide),way);
            const float flat=h>1e-4f ? h : 1.0f;
            want[0]=way[0]*flat;want[2]=way[2]*flat;
        }
        if(j.m.obstTop>floorY)floorY=j.m.obstTop;
    }
    // Learned walls: turned off from a turn's radius out (more closing fast), never flown into.
    const float r=s*s/(k.maxG*kG);
    for(const auto& w:learned)if(Holds(w,pos,ms))TurnOff(w,j,pos,r,want);
    // A confirmed escape keeps a stable steering goal despite the
    // conflicting learned normals. The edge, ground and ceiling still win.
    if(!locked && obstacle::Active(j.m.escape,pos,ms))std::memcpy(want,j.m.escape.direction,12);
    // The soft edge last: coming back in comes before its fight, its target out there, a learned wall.
    SoftEdge(j,pos,want,ms);
    // An imminent 3D hull detour (side/under) must not be pushed straight back into the ship by SoftEdge.
    if(boxPlan.urgent && boxPlan.mode==obstacle::DetourMode::side)std::memcpy(want,boxPlan.dir,12);
    else if(boxPlan.urgent && boxPlan.mode==obstacle::DetourMode::under && want[1]>boxPlan.dir[1]) {
        want[1]=boxPlan.dir[1];Normalize(want);
    }
    // Sinking: the lowest it gets is the bottom of a pull-out begun kPullReact from now (PredictPullOut: at the g its stores
    // leave it, against gravity, gaining speed), over the ground where that bottom is as well (rising terrain past the
    // look-ahead's point).
    float bottom=pos[1];
    if(s>1.0f && j.m.vel[1]<0.0f) {
        const PullOut p=PredictPullOut(PullOutFor(j,k));
        bottom-=p.drop;
        float flat[3]={j.m.vel[0],0.0f,j.m.vel[2]};
        if(Normalize(flat)) {
            const float end[3]={pos[0]+flat[0]*p.run,pos[1],pos[2]+flat[2]*p.run};
            const float under=GroundClearance(end);
            if(under!=kNoGround && end[1]-under>floorY)floorY=end[1]-under;
        }
    }
    if(bottom<floorY+kMinAlt) {
        // Pulling up, never turning back at the same time: `want` behind it made JetSteer's shortest arc go through
        // straight down (over a tower, its target behind it, a jet dived at -47 deg to 1 m: the offline flight test).
        // Up first, along its way; the turn after.
        float flatV[3]={j.m.vel[0],0.0f,j.m.vel[2]};
        if(Normalize(flatV) && want[0]*flatV[0]+want[2]*flatV[2]<0.0f) {
            const float hw=std::sqrt(want[0]*want[0]+want[2]*want[2]);
            want[0]=flatV[0]*hw;want[2]=flatV[2]*hw;
        }
        const float need=Clamp((floorY+kMinAlt-bottom)/40.0f,0.3f,0.8f);
        if(want[1]<need){want[1]=need;Normalize(want);}
        // Over what is ahead: kObstMargin times the slope from here to its top, kObstSteep at most, as the path's own
        // climb (the sine itself, not one normalized away).
        const float slope=rise>0.0f ? Clamp(kObstMargin*rise/std::sqrt(rise*rise+toObst*toObst),0.0f,kObstSteep) : 0.0f;
        const float h=std::sqrt(want[0]*want[0]+want[2]*want[2]);
        if(want[1]<slope && h>1e-4f) {
            const float keep=std::sqrt(1.0f-slope*slope)/h;
            want[0]*=keep;want[2]*=keep;want[1]=slope;
        }
    }
    const float rising=pos[1]+(j.m.vel[1]>0.0f ? j.m.vel[1]*kLookAhead : 0.0f);
    if(rising>top && want[1]>-0.15f){want[1]=-0.15f;Normalize(want);}
}

void RotorAvoid(Jet& j,const Kind& k,const Jet* mother,const float* pos,float clear,float* goal,float* speed,
                ULONGLONG ms) noexcept {
    Motion& mo=j.m;
    const float craftR=flightplan::Radius(j.trafficSize);
    const float groundY=clear!=kNoGround ? pos[1]-clear : (mo.groundSeen ? mo.groundY : -1e9f);
    const float ceilY=CeilingY()-kCeilingGap;
    if(ms<mo.rotorEscapeUntil) {
        const float pull=craftR+50.0f;
        goal[0]=pos[0]+mo.rotorEscapeDir[0]*pull;
        goal[1]=Clamp(pos[1]+mo.rotorEscapeDir[1]*pull,groundY>-1e8f ? groundY+kMinAlt : pos[1],ceilY);
        goal[2]=pos[2]+mo.rotorEscapeDir[2]*pull;
        return;
    }
    const void* ignoreTarget=j.phase==jetphase::Phase::recover && mother ? mother->Vehicle()
                             : (k.weapon==Weapon::charge ? j.t.target : nullptr);
    float wantDir[3]={goal[0]-pos[0],goal[1]-pos[1],goal[2]-pos[2]};
    const float toDist=Len(wantDir);
    const float curSpeed=Len(mo.vel);
    if(toDist>1.0f){wantDir[0]/=toDist;wantDir[1]/=toDist;wantDir[2]/=toDist;}
    else if(curSpeed>1.0f){wantDir[0]=mo.vel[0]/curSpeed;wantDir[1]=mo.vel[1]/curSpeed;wantDir[2]=mo.vel[2]/curSpeed;}
    else {wantDir[0]=0.0f;wantDir[1]=0.0f;wantDir[2]=1.0f;}

    float probeDir[3]={curSpeed>=3.0f ? mo.vel[0]/curSpeed : wantDir[0],
                       curSpeed>=3.0f ? mo.vel[1]/curSpeed : wantDir[1],
                       curSpeed>=3.0f ? mo.vel[2]/curSpeed : wantDir[2]};
    if(!Normalize(probeDir))std::memcpy(probeDir,wantDir,12);
    float flatDir[3]={probeDir[0],0.0f,probeDir[2]};
    if(!Normalize(flatDir)){flatDir[0]=0.0f;flatDir[2]=1.0f;}

    if(mo.obstUntil) {
        if(ms>mo.obstUntil)ClearTrackedObstacle(mo);
        else if(mo.obstHasBox) {
            const float refV[3]={curSpeed>=2.0f ? mo.vel[0] : wantDir[0]*10.0f,
                                 curSpeed>=2.0f ? mo.vel[1] : wantDir[1]*10.0f,
                                 curSpeed>=2.0f ? mo.vel[2] : wantDir[2]*10.0f};
            if(!obstacle::BoxStillRelevant(pos,refV,mo.obstBox,craftR,mo.obstMode!=obstacle::DetourMode::none))
                ClearTrackedObstacle(mo);
        } else if(HorizDist(pos,mo.obstAt)>craftR+240.0f) {
            ClearTrackedObstacle(mo);
        }
    }

    const float refSpeed=std::fmax(*speed,curSpeed);
    const bool cruises=k.weapon==Weapon::drones && !CarrierOf(k.role).hovers;
    const float turnR=cruises ? std::fmax(refSpeed*refSpeed/(kG*std::tan(kCruiseBank)),150.0f)
                              : std::fmax(refSpeed*refSpeed/(2.0f*std::fmax(k.brake,1.0f))+craftR,60.0f);
    const float look=Clamp(std::fmax(refSpeed*6.0f+craftR,cruises ? turnR*1.65f+craftR : 0.0f),craftR+70.0f,1200.0f);
    if(toDist>5.0f || curSpeed>2.0f) {
        auto cast=[&](const float* offset,const float* dir3) noexcept {
            const float a[3]={pos[0]+offset[0],pos[1]+offset[1],pos[2]+offset[2]};
            const float b[3]={a[0]+dir3[0]*look,a[1]+dir3[1]*look,a[2]+dir3[2]*look};
            float mapHit[3]{};
            const float mapDist=MapRay(a,b,mapHit);
            obstacle::HullHit hullHit{};
            const float hullDist=AircraftObstacleRayEx(a,b,j.Vehicle(),ignoreTarget,&hullHit);
            if(hullDist>=0.0f && (mapDist<0.0f || hullDist<=mapDist)) {
                const float topH=hullHit.hasBox ? hullHit.box[4] : hullHit.point[1]+kMinAlt;
                RecordObstacle(j,pos,hullHit.point,topH,true,&hullHit,6.0f,ms);
            } else if(mapDist>=0.0f) {
                const float in[3]={mapHit[0]+dir3[0]*2.0f,mapHit[1]-kObstSink,mapHit[2]+dir3[2]*2.0f};
                const float from[3]={in[0],(pos[1]>mapHit[1] ? pos[1] : mapHit[1])+kRoofProbe,in[2]};
                float roof[3]{};
                const float topM=MapRay(from,in,roof)>=0.0f ? roof[1] : from[1];
                RecordObstacle(j,pos,mapHit,topM,false,nullptr,6.0f,ms);
            }
        };
        const float zero[3]{};
        cast(zero,probeDir);
        const float right[3]={flatDir[2],0.0f,-flatDir[0]};
        const float sideHalf=std::fmax(craftR*0.7f,8.0f);
        const int slot=mo.sweep++%3;
        if(slot==0){const float off[3]={right[0]*sideHalf,0.0f,right[2]*sideHalf};cast(off,probeDir);}
        else if(slot==1){const float off[3]={-right[0]*sideHalf,0.0f,-right[2]*sideHalf};cast(off,probeDir);}
        else {cast(zero,wantDir);}
    }

    if(!mo.obstUntil)return;
    if(mo.obstHasBox) {
        const float trendV[3]={curSpeed>=2.0f ? mo.vel[0] : wantDir[0]*refSpeed,
                               curSpeed>=2.0f ? mo.vel[1] : wantDir[1]*refSpeed,
                               curSpeed>=2.0f ? mo.vel[2] : wantDir[2]*refSpeed};
        const obstacle::BoxAvoidPlan plan=obstacle::PlanBoxAvoid(pos,trendV,wantDir,mo.obstBox,craftR,turnR,groundY,ceilY,
                                                                 kMinAlt,mo.obstMode,mo.obstSide);
        mo.obstMode=plan.mode;
        if(plan.mode==obstacle::DetourMode::side)mo.obstSide=plan.side;
        if(plan.mode!=obstacle::DetourMode::none) {
            const float step=std::fmax(look*0.65f,craftR+120.0f);
            goal[0]=pos[0]+plan.dir[0]*step;
            goal[2]=pos[2]+plan.dir[2]*step;
            if(plan.mode==obstacle::DetourMode::over) {
                if(goal[1]<plan.floorLift)goal[1]=plan.floorLift;
            } else if(plan.mode==obstacle::DetourMode::under) {
                if(goal[1]>plan.ceilingCap)goal[1]=plan.ceilingCap;
            } else {
                goal[1]=Clamp(pos[1]+plan.dir[1]*step,groundY>-1e8f ? groundY+kMinAlt : pos[1]-40.0f,ceilY);
            }
            if(!cruises && plan.urgent && *speed>k.cruise*0.6f)*speed=k.cruise*0.6f;
        }
    } else if(HorizDist(pos,mo.obstAt)<look) {
        const float needY=mo.obstTop+kMinAlt+craftR*0.35f;
        if(needY<ceilY && goal[1]<needY)goal[1]=needY;
    }
}

void ResetWalls() noexcept {
    for(auto& w:learned)w=Wall{};
}

// The ground as a hard floor. The plugin sets the body's velocity, and at 150-200 m/s (2.5-3.5 m a frame) a dive
// went through the terrain and on under it (2026-10-04: a fighter inverted at 120 m/s to -460, doll drones half
// under the ground over their targets). So after the frame's steering:
//  - over the ground, its descent is cut to stop kFloorGap over the floor: the surface under it, or where the
//    next kFloorSweep frames of its track meet the ground. Only the descent: it is not lifted (a carrier or a
//    jet standing on the ground stays put; terrain rising ahead is Guard's);
//  - under the ground (its position under the surface: clear < -rest; or no ground under it at all and
//    below the surface last seen under it, off the map's edge) it climbs at kFloorClimb at least.
// `clear` is the clearance the floor is kept from (kNoGround: none found): GroundClearance(pos) for the NPCs (rest 0),
// a player craft's bottom's (playerjet FloorClear, rest its position's height over its bottom). Sunk is the position
// under the surface, not the bottom: a craft standing on a bump reads its bottom a few cm under it, and taking that
// for sunk threw it up at kFloorClimb every time it settled (the user, 2026-10-07: the aircraft shake on the ground).
constexpr float kFloorGap=1.0f,kFloorClimb=80.0f,kFloorSweep=3.0f;
void HoldOffGround(Jet& j,const float* pos,float clear,float dt,ULONGLONG ms,float rest) noexcept {
    Motion& mo=j.m;
    if(clear!=kNoGround){mo.groundY=pos[1]-clear;mo.groundSeen=true;}
    if(!mo.groundSeen)return;
    const bool under=clear!=kNoGround ? clear< -rest : pos[1]<mo.groundY-rest;
    float floorY=mo.groundY,need=kFloorClimb;
    if(!under) {
        if(mo.vel[1]>=0.0f)return;
        // Along its track from its bottom (`rest` under its position), what it meets in the position's units (+ rest): from
        // the position it met only what rose to its centre, and that was taken for its bottom's floor (rest m too low).
        const float from[3]={pos[0],pos[1]-rest,pos[2]};
        const float end[3]={from[0]+mo.vel[0]*dt*kFloorSweep,from[1]+mo.vel[1]*dt*kFloorSweep-kFloorGap,from[2]+mo.vel[2]*dt*kFloorSweep};
        float hit[3];
        if(MapRay(from,end,hit)>=0.0f && hit[1]+rest>floorY && hit[1]<from[1])floorY=hit[1]+rest;
        need=(floorY+kFloorGap-pos[1])/dt;
        if(need>0.0f)need=0.0f;
    }
    if(mo.vel[1]>=need)return;
    const float was=mo.vel[1];
    mo.vel[1]=need;
    if(Cfg().debug && ms-mo.floorLogAt>=1000) {
        mo.floorLogAt=ms;
        Log("JET v=%p held off the ground%s: y=%.0f floor=%.0f vy %.1f -> %.1f",j.Vehicle(),under ? " (under it)" : "",
            pos[1],floorY,was,mo.vel[1]);
    }
}

// A rotor craft (FlightModel::rotor): no wing, so it goes where it wants at any speed, hovering still over its
// station. Its velocity closes on the one that stops it at `goal` (at most `speed`, braking at its kind's brake:
// the speed that can still stop there, sqrt(2 brake d)) at its thrust; its body leans into that acceleration
// (up = acceleration + gravity, as a rotor's thrust does) as its kind's Lean says, the nose on `face`.
// `climb`: m/s up or down at the most (kHoverClimb; a blast drone dives faster). j.m.thrust gets the thrust
// asked for (gravity held, the acceleration, the drag shown), which the lean and the thrusters follow; j.m.power the
// engine's share of its full thrust that takes (hover_lift.h Power).
void Hover(Jet& j,const Kind& k,const unsigned char* v,const float* pos,const float* goal,const float* face,float speed,float climb,
           float dt,float lift,bool npcGoal) noexcept {
    const Lean& how=*k.lean;
    Motion& mo=j.m;
    // NPC goals stop inside their soft edge, but a withdrawal's (SoftEdgeHolds: it leaves the map, Away reaps it out
    // there). Player flight and its hail retain their requested goal instead.
    float inside[3];
    std::memcpy(inside,goal,12);
    if(npcGoal && SoftEdgeHolds(j))airbound::ClampIn(JetSoftBox(j),inside,0.0f);
    goal=inside;
    float to[3]={goal[0]-pos[0],0.0f,goal[2]-pos[2]};
    const float d=Len(to);
    float wantV[3]={0.0f,0.0f,0.0f};
    if(Normalize(to)) {
        const float stop=std::sqrt(2.0f*k.brake*d),s=stop<speed ? stop : speed;
        wantV[0]=to[0]*s;wantV[2]=to[2]*s;
    }
    wantV[1]=Clamp((goal[1]-pos[1])*0.5f,-climb,climb);
    float acc[3];
    const float respond=how.respond>dt ? how.respond : dt;
    const hover::Budget budget{k.thrust,lift,how.jerk};
    hover::Accel(wantV,mo.vel,respond,budget,mo.acc,dt,acc);   // hover_lift.h
    std::memcpy(mo.acc,acc,12);
    for(int i=0;i<3;++i)mo.vel[i]+=acc[i]*dt;
    hover::Thrust(acc,mo.vel,how.drag,kG,mo.thrust);
    mo.power=hover::Power(mo.thrust,budget,kG);   // the engine: the player's throttle readout, the sound, the flames
    float nose[3]={face[0]-pos[0],0.0f,face[2]-pos[2]};
    if(!Normalize(nose)) {
        const float* m=reinterpret_cast<const float*>(v+kMatrix);
        nose[0]=m[8];nose[1]=0.0f;nose[2]=m[10];
        if(!Normalize(nose)){nose[0]=0;nose[2]=1;}
    }
    // The lean: the horizontal thrust against gravity (its fore-and-aft part times pitchShare, the sideways part
    // times bank), at most maxLean.
    const float fore=mo.thrust[0]*nose[0]+mo.thrust[2]*nose[2];
    const float across[2]={mo.thrust[0]-nose[0]*fore,mo.thrust[2]-nose[2]*fore};
    const float side[3]={nose[0]*fore*how.pitchShare+across[0]*how.bank,0.0f,nose[2]*fore*how.pitchShare+across[1]*how.bank};
    float up[3]={side[0],kG,side[2]};
    const float flat=std::sqrt(side[0]*side[0]+side[2]*side[2]);
    if(std::atan2(flat,kG)>how.maxLean) {
        const float h=std::tan(how.maxLean)*kG/flat;
        up[0]*=h;up[2]*=h;
    }
    Normalize(up);
    // The nose across `up` (the body's forward lies in the plane the lean makes).
    const float along=Dot(nose,up);
    for(int i=0;i<3;++i)nose[i]-=up[i]*along;
    Normalize(nose);
    Attitude(j,k,v,nose,up);
}

// A carrier that never hovers (the Arsenal Bird: 200 m across, AC7's flies its beat slow and nose first) flies as the
// aircraft it looks like, not as Hover's rotor craft (which slid its velocity onto the goal whatever its nose did, and
// swung the nose onto it at its roll rate: the user, 2026-11-29: 「武库鸟的移动是什么垃圾东西」):
//  - along its track: its velocity is its heading times its speed, never sideways;
//  - it turns by banking, coordinated (yaw rate g tan(bank) / speed): the bank it wants turns its heading onto the goal in
//    kCruiseTurnTau, at most kCruiseBank, and the bank closes on that in kCruiseBankTau at most its kind's roll rate, so a
//    turn rolls in, holds and rolls out instead of snapping;
//  - its speed closes on the one asked for (at least its kind's minSpeed: it never stops) in its Lean's respond, at its
//    thrust / brake, the acceleration eased at its Lean's jerk;
//  - its climb: kCruiseClimbGain of the height to go a second, at most kCruiseClimbShare of its speed (a shallow path),
//    the vertical speed changed at most kCruiseVyAcc;
//  - its nose along its path (climbing, up), its wings banked.
// j.m.thrust and j.m.power as Hover's (its sound and flames read them).
void Cruise(Jet& j,const Kind& k,const unsigned char* v,const float* pos,const float* goal,float speed,float climb,float dt) noexcept {
    const Lean& how=*k.lean;
    Motion& mo=j.m;
    float inside[3];
    std::memcpy(inside,goal,12);
    if(SoftEdgeHolds(j))airbound::ClampIn(JetSoftBox(j),inside,0.0f);
    // Its heading: its track (the velocity set last frame), else its nose.
    float head[3]={mo.vel[0],0.0f,mo.vel[2]};
    float s=Len(head);
    if(!Normalize(head)) {
        const float* m=reinterpret_cast<const float*>(v+kMatrix);
        head[0]=m[8];head[1]=0.0f;head[2]=m[10];
        if(!Normalize(head)){head[0]=0.0f;head[2]=1.0f;}
        s=0.0f;
    }
    // Its speed.
    const float sw=Clamp(speed,k.minSpeed,k.cruise);
    const float respond=how.respond>dt ? how.respond : dt;
    const float aw=Clamp((sw-s)/respond,-k.brake,k.thrust);
    const float jerk=how.jerk>0.0f ? how.jerk*dt : 1e9f;
    mo.along+=Clamp(aw-mo.along,-jerk,jerk);
    s=std::fmax(s+mo.along*dt,0.0f);
    // Its turn: the heading error the x->z way round (+: the goal that way), the bank that turns it, the turn that bank makes.
    float to[3]={inside[0]-pos[0],0.0f,inside[2]-pos[2]};
    float err=0.0f;
    if(Normalize(to))err=std::atan2(head[0]*to[2]-head[2]*to[0],head[0]*to[0]+head[2]*to[2]);
    const float sv=std::fmax(s,1.0f);
    const float yawMost=kG*std::tan(kCruiseBank)/sv;
    const float bankWant=std::atan(Clamp(err/kCruiseTurnTau,-yawMost,yawMost)*sv/kG);
    mo.bank+=Clamp((bankWant-mo.bank)/kCruiseBankTau,-k.roll,k.roll)*dt;
    const float yaw=kG*std::tan(mo.bank)/sv*dt;
    const float c=std::cos(yaw),sn=std::sin(yaw);
    const float hx=head[0]*c-head[2]*sn,hz=head[0]*sn+head[2]*c;
    head[0]=hx;head[2]=hz;
    Normalize(head);
    // Its climb.
    const float climbMost=std::fmin(climb,kCruiseClimbShare*sv);
    const float vyWant=Clamp((inside[1]-pos[1])*kCruiseClimbGain,-climbMost,climbMost);
    const float vyStep=Clamp(vyWant-mo.vel[1],-kCruiseVyAcc*dt,kCruiseVyAcc*dt);
    mo.acc[0]=head[0]*mo.along;mo.acc[1]=vyStep/(dt>0.0f ? dt : 1.0f);mo.acc[2]=head[2]*mo.along;
    mo.vel[0]=head[0]*s;mo.vel[1]+=vyStep;mo.vel[2]=head[2]*s;
    // The thrust it takes (along its track: the acceleration and the drag shown; up: gravity), its engine's share.
    for(int i=0;i<3;++i)mo.thrust[i]=head[i]*(mo.along+how.drag*s);
    mo.thrust[1]=kG+mo.acc[1];
    mo.power=hover::Power(mo.thrust,hover::Budget{k.thrust,0.0f,how.jerk},kG);
    // Its body: the nose along its path, the wings banked into the turn (lift toward the turn's centre, `side`).
    float nose[3]={head[0]*sv,mo.vel[1],head[2]*sv};
    Normalize(nose);
    const float side[3]={-head[2],0.0f,head[0]};
    const float cb=std::cos(mo.bank),sb=std::sin(mo.bank);
    float up[3]={side[0]*sb,cb,side[2]*sb};
    const float along=Dot(nose,up);
    for(int i=0;i<3;++i)up[i]-=nose[i]*along;
    Normalize(up);
    Attitude(j,k,v,nose,up);
}

// The circle round the anchor, patrol out (plus patrolStep per jet ahead of it in its flight, so they do not
// share one circle), counterclockwise. Returns the speed to fly it at (see kLoiterTan).
float Patrol(const Jet& j,const float* pos,const float* anchor,float height,float* want) noexcept {
    const Kind& k=KindOf(j);
    const float r=k.patrol+k.patrolStep*static_cast<float>(j.wing%kPatrolRings);
    float out[3]={pos[0]-anchor[0],0,pos[2]-anchor[2]};
    float dist=Len(out);
    if(!Normalize(out)){out[0]=1;out[2]=0;dist=0.0f;}
    const float tangent[3]={out[2],0,-out[0]};
    const float pull=Clamp((r-dist)/r,-1.5f,1.5f);
    const float dir[3]={tangent[0]+out[0]*pull,0,tangent[2]+out[2]*pull};
    Level(pos,dir,height,want);
    return Clamp(std::sqrt(r*kG*kLoiterTan),k.minSpeed*kLoiterMin,k.cruise);
}

// A ferry's passes (the paratroop plane; ferry_line.h): along its line through the drop point, either way in turn, at
// FerrySpeed, `height` over it (Level). Not round the point: a strike body's Patrol circle is 1000 m round its anchor, so it
// never came within transport.cpp's reach of the point; nor at it: chasing the point went by 288 m abeam and turned round
// over the map (2026-10-10).
float FerrySpeed(const Kind& k) noexcept { return Clamp(k.minSpeed*kLoiterMin,k.minSpeed,k.cruise); }
float FerryTurn(const Kind& k) noexcept { return TurnRadiusOf(k,1.0f,FerrySpeed(k)); }

void BombLine(const float* pos,const float* at,const float* dir,float lead,float height,float* want) noexcept {
    const float rel[3]={pos[0]-at[0],0.0f,pos[2]-at[2]};
    const float along=Dot(rel,dir)+lead;
    const float to[3]={at[0]+dir[0]*along-pos[0],0.0f,at[2]+dir[2]*along-pos[2]};
    Level(pos,to,height,want);
}
float BombLead(float speed) noexcept { const float r=airbound::TurnRadius(speed,std::sqrt(kBombG*kBombG-1.0f));return r>ferry::kLeadLeast ? r : ferry::kLeadLeast; }
float Ferry(Jet& j,const float* pos,float height,float* want) noexcept {
    const Kind& k=KindOf(j);
    float way[3];
    if(ferry::Steer(j.ferryLine,j.ferryPass,pos,j.m.vel,ferry::Lead(FerryTurn(k)),way) && !j.reap) {
        j.reap=true;   // deleted there (JetReap)
        Log("JET v=%p ferry: its last pass is over at (%.0f,%.0f), off the map: deleting",j.Vehicle(),pos[0],pos[2]);
    }
    Level(pos,way,height,want);
    return FerrySpeed(k);
}

void Wing(Jet& j,const Kind& k,unsigned char* v,const float* pos,float clear,const float* nose,float* want,float speed,float dt,
          ULONGLONG ms) noexcept {
    using perfprobe::work::Air;
    perfprobe::work::AirClock timer;
    // A play area too small for its turns at full speed: no faster than turns inside it (TightSpeed). A bomber on its
    // run keeps its run's speed, a sortie's straight pass (StraightSortie: in, down its line and out, never round) its
    // attack speed.
    if(j.mode!=Mode::bomb && !StraightSortie(j)){const float most=TightSpeed(k,airbound::HalfOf(PlayBox()));if(speed>most)speed=most;}
    Ahead(j,pos,ms);
    timer.Mark(Air::Ahead);
    Guard(j,pos,clear,want,ms);
    timer.Mark(Air::Guard);
    const float* m=reinterpret_cast<const float*>(v+kMatrix);
    float up[3];
    float bodyUp[3]={m[4],m[5],m[6]};
    if(!Normalize(bodyUp)){bodyUp[0]=0;bodyUp[1]=1;bodyUp[2]=0;}
    const auto airMotion=fixedwing::CurrentAir(pos);
    JetSteer(j,k,nose,bodyUp,want,speed,dt,up,airMotion);
    float dir[3];airMotion.Relative(j.m.vel,dir);
    if(!Normalize(dir))std::memcpy(dir,nose,12);
    PitchBy(j.m.aoa,dir,up);
    Attitude(j,k,v,dir,up);
    timer.Mark(Air::Controls);
    if(k.pose==Pose::elevons)Elevons(j,k,v,dt);
    else if(k.pose==Pose::flap)Flap(j,k,v,dt);
    NpcGear(v,Len(j.m.vel),dt);   // the landing gear up in flight (gear.cpp; a model without it: nothing)
    // The exhaust (booster.cpp JetFlames): burning with its engine's lever (JetSteer, wing_engine.h), the afterburner
    // where the thrust it commands is saturated.
    JetFlames(v,Clamp(j.m.power,0.4f,1.0f),wing::Burner(j.m.power),ms);
    JetSmoke(v,Entering(j,ms),ms);   // arriving: smoke from its exhausts (booster.cpp)
    timer.Mark(Air::Visual);
}
}  // namespace jet
}  // namespace crew
