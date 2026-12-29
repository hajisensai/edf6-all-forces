// The jets' sorties (docs/plans/plan-2026-10-25-strikes.md §1.2; the user's strike list, 2026-10-25: 「打一轮就走」): a sortie
// call's jets (tools/calls.py `sortie`, its SupportAircraft::sortie: ActivateSupportAircraft, jet_spawn.cpp) come in from
// off the map through the support deployment as every call's, make one pass of their kind at the mark and withdraw
// (Away follows the sortie heading to the mission boundary, where the dispatcher deletes it with its crew). Their
// weapons are their own stores (the native rounds every machine sees), fired through jet_combat.cpp Fire as ever; what a
// sortie changes is the way in, what is struck and when it is over. Geometry: src/sortie_plan.h.
//   gunRun       the strafe down its line (runHalf; drawn on the map, or a click's least line along the way in:
//                support_dispatch.cpp Plan) once, a closing gun run (its rounds walked down the line as it dives in),
//                its guns, rockets and missiles on it and its bombs along it a gap apart (SortieFire), then away
//                (MarkedRun, src/strike_path.h: never a lap)
//   missilePass  level kMissilePassAlt over the mark along its line at its attack speed, the nose put on each target
//                ahead in turn for its air-to-ground missiles (each at another target: SortieStruck), on past the mark
//   gunshipLap   the gunship's own circle round the mark and its shells, one lap counted (sortie::Lap), then away
//   airSweep     in from off the map to over the mark at its attack speed, the flyers about the mark fought as any jet's
//                dogfight (jet.cpp Guide: Attack, its Chase and Missile; a circle round the mark while it looks), nothing
//                on the ground taken (jet_combat.cpp VisitTarget: sortie_plan.h SweepTakes); away once the sky there is
//                clear, its air rounds spent, none came or its time is up (sortie_plan.h SweepStep)
// Every other pass that finds nothing to strike gives up after kSearchMs, or once past the mark on its line.
#include "jet_internal.h"
#include "config.h"
#include "sortie_plan.h"
#include "flight_plan.h"
#include "tactical.h"
#include "plugin_log.h"

namespace crew {
namespace jet {
namespace {
void EndDroneObservation(Jet& j,int run,bool complete) noexcept {
    auto& o=j.drone.observation;
    if(!o.active)return;
    // NoteTactical records real hostile HP loss by attacking vehicle. A missile fired earlier can also
    // account for this timestamp. Ammo spent and hostile damage are deliberately logged separately.
    std::uint64_t hitAt=0;
    if(tactical::teamRows.Allocated()){
        tactical::Lock lock(false);
        const auto* hit=tactic::FindAttacker(tactical::teamRows[0].dealt,j.Vehicle());
        if(hit && hit->at>o.start && hit->at<=o.previous)hitAt=hit->at;
    }
    Log("JET v=%p M101 pass %d complete=%d longestGunTriggerMs=%llu gunAmmoSpent=%d vehicleEnemyHpLossAtMs=%llu (all weapons) passStart=%llu",
        j.Vehicle(),run,complete,static_cast<unsigned long long>(o.longest),o.spent,static_cast<unsigned long long>(hitAt),
        static_cast<unsigned long long>(o.start));
    o.active=false;
}
void Done(Jet& j,const char* why,ULONGLONG ms) noexcept {
    j.sortie.done=true;
    Withdraw(j,why,ms);
}
// Level at `height` toward the point `lead` m on along the pass from where it is.
void Run(const Jet& j,const float* pos,float height,float lead,float* want) noexcept {
    float p[3];sortie::Ahead(j.sortie.line,pos,lead,p);
    const float to[3]={p[0]-pos[0],0.0f,p[2]-pos[2]};
    Level(pos,to,height,want);
}
// The nose on `aim` (no steeper down than kNoseDown), and up off it below `floorY`.
constexpr float kNoseDown=-0.5f;
void NoseOn(const float* pos,const float* aim,float floorY,float* want) noexcept {
    float d[3]={aim[0]-pos[0],aim[1]-pos[1],aim[2]-pos[2]};
    if(!Normalize(d)){d[0]=0.0f;d[1]=0.0f;d[2]=1.0f;}
    if(d[1]<kNoseDown)d[1]=kNoseDown;
    if(pos[1]<floorY && d[1]<0.15f)d[1]=0.15f;
    std::memcpy(want,d,12);
    Normalize(want);
}
// Its last missile (Fire's missileAt) taken as a shot at its target: that one struck (another next), one more fired.
void CountMissile(Jet& j) noexcept {
    Sortie& s=j.sortie;
    if(j.t.missileAt==s.missileSeen)return;
    s.missileSeen=j.t.missileAt;
    ++s.fired;
    if(j.t.target && s.struckCount<static_cast<int>(sizeof(s.struck)/sizeof(s.struck[0])))s.struck[s.struckCount++]=j.t.target;
    j.t.lockAt=0;
    Log("JET v=%p sortie: missile %d away",j.Vehicle(),s.fired);
}
const char* const kPassNames[]={"none","gun run","missile pass","gunship lap","heli strafe","heli circle","air sweep"};
static_assert(sizeof(kPassNames)/sizeof(kPassNames[0])==static_cast<std::size_t>(SortiePass::airSweep)+1,"a name per pass");
// Its rounds for a flyer: its guns' and its air-to-air missiles' (every homing round where no store is known).
int AirRounds(const Arms& a) noexcept {
    int n=a.guns>0 ? a.guns : 0;
    if(a.storeCount==0)return n+(a.missiles>0 ? a.missiles : 0);
    for(int i=0;i<a.storeCount;++i)
        if(a.stores[i].spec->role==StoreRole::air && a.stores[i].ammo>0)n+=a.stores[i].ammo;
    return n;
}
const char* SweepEndWhy(sortie::SweepEnd e) noexcept {
    switch(e) {
    case sortie::SweepEnd::cleared: return "sortie: the sky over the mark cleared";
    case sortie::SweepEnd::empty: return "sortie: no flyer over the mark";
    case sortie::SweepEnd::spent: return "sortie: its air rounds spent";
    case sortie::SweepEnd::expired: return "sortie: its sweep's time up";
    case sortie::SweepEnd::none: break;
    }
    return "sortie";
}
// The strafe's nose on `aim`: the guns and rockets fire along the nose, which rides the angle of attack above the path,
// so the path is aimed under the line to it by the nose's offset (as jet_combat.cpp GunToward); no steeper than
// kNoseDown, and up off it below `floorY` (its planned floor less flight_plan.h kFloorDip).
void StrafeNose(const Jet& j,const float* pos,const float* nose,const float* aim,float floorY,float* want) noexcept {
    Toward(pos,aim,want);
    float path[3]={j.m.vel[0],j.m.vel[1],j.m.vel[2]};
    if(Normalize(path)) {
        float aimed[3];
        for(int i=0;i<3;++i)aimed[i]=want[i]-(nose[i]-path[i]);
        if(Normalize(aimed))std::memcpy(want,aimed,12);
    }
    if(want[1]<kNoseDown)want[1]=kNoseDown;
    if(pos[1]<floorY && want[1]<0.15f)want[1]=0.15f;
    Normalize(want);
}
// m over the mark of the highest ground or building on its lane (the band it strafes and bombs, kLaneHalfGun either side
// of its line, from its line's start to a pull-out's run past its end): rays straight down every kProfileStep m, once.
constexpr float kProfileStep=40.0f,kProfilePast=250.0f,kProfileFrom=900.0f,kProfileTo=400.0f;
constexpr int kProfileMost=96;
float LaneTop(const sortie::Line& l,float half) noexcept {
    const float mark=l.at[1],length=2.0f*half+kProfilePast;
    int steps=static_cast<int>(length/kProfileStep)+1;
    if(steps>kProfileMost)steps=kProfileMost;
    const float step=length/static_cast<float>(steps>1 ? steps-1 : 1);
    float top=-1e9f;
    for(int i=0;i<steps;++i) {
        const float along=-half+step*static_cast<float>(i);
        for(int k=-1;k<=1;++k) {
            const float across=spread::kLaneHalfGun*static_cast<float>(k);
            const float x=l.at[0]+l.dir[0]*along+l.side[0]*across,z=l.at[2]+l.dir[2]*along+l.side[2]*across;
            const float from[3]={x,mark+kProfileFrom,z},to[3]={x,mark-kProfileTo,z};
            float hit[3];
            if(MapRay(from,to,hit)>=0.0f && hit[1]-mark>top)top=hit[1]-mark;
        }
    }
    return top>-1e8f ? top : 0.0f;
}
// Its run planned once, on its first frame on it (flight_plan.h; the user, 2026-11-30: 「没机炮的轰炸其实可以不用俯冲投弹」,
// 「俯冲投弹的距离不够啊…投弹没完成就往天上避让了」): level over the lane with bombs only, else a dive whose floor keeps
// it over its lane's ground and buildings, its bombs' blast and its pull-out's drop, the whole line down; every other
// lane a layer up (its formation never level with its neighbours). The aircraft are the owner's and flown only there
// (jet_spawn.cpp ActivateSupportAircraft): every other machine sees the game's replication of them, no message.
// The dive's floor is taken at the slope it comes onto it at: its floor over the lead it closes to (strike::CloseLead of its
// preferred lead; its closing dive shallows from its opening to that).
void PlanRun(Jet& j,const Kind& kind,const Arms& arms,float preferred,float closeOut) noexcept {
    Sortie& s=j.sortie;
    s.planned=true;
    const float top=LaneTop(s.line,s.runHalf);
    const float mass=j.burden.mass>1.0f ? j.burden.mass : 1.0f;
    s.level=flightplan::LevelRun(arms.hasGun,arms.hasRocket);
    s.layer=flightplan::Layer(s.place);
    s.levelOver=flightplan::LevelOver(top);
    const bool bombs=arms.bombs>0;
    s.floorOver=flightplan::DiveFloor(top,bombs,kind.attack,kind.maxG/mass,strike::CloseLead(preferred,closeOut));
    Log("JET v=%p sortie: run planned %s, its lane's top %.0f m over the mark, %s %.0f m, layer +%.0f m",j.Vehicle(),
        s.level ? "level (bombs only)" : "a dive",top,s.level ? "flown at" : "its floor",s.level ? s.levelOver : s.floorOver,
        s.layer);
}
// The marked strafe (a gun run along its lane, src/strike_path.h; the user, 2026-11-26: 「需要绕一或n圈才能进入航线，应该
// 直接进入航线才对」, 2026-11-29: 「那个入场轰炸又绕圈去了」). In from its entry (support_entry.h AirRoute: on the line
// produced, heading along it) at the height (ClosingHeight) its closing strafe lasts the line from, onto its lane by the
// capture field (strike::CaptureCourse at its hardest turn) from wherever it is beside it; its nose down onto the line's
// start a settle before its lead reaches it (strike::NextLeg), then on the point walking down the line as its lead
// closes from its guns' reach to half that (strike::StrafePoint; (2 half + lead - closing) / speed s: ClosingSeconds,
// the user 2026-12-10: 「他完全不像一个正常的飞机支援」, a 260 m line held 1.1 s at the jet's own speed before), guns,
// rockets and missiles (Fire: by its stores) on it while it is on the band (strike::OnBand), to the line's end; then
// away on its lane's break (SortieAway). No leg leads back:
// made short of its window it strafes what of the line is left ahead of it, past the line's end it is done; it never
// comes round for the line (the old run's "missed" teardrop: a lap, the outer slots of a four-jet flight every time).
void MarkedRun(Jet& j,const Kind& kind,const Arms& arms,const float* pos,const float* nose,float along,ULONGLONG ms,
               float* want,float* speed,bool* gunsOk,bool* missileOk) noexcept {
    Sortie& s=j.sortie;
    const sortie::Line& l=s.line;
    const float mark=l.at[1],half=s.runHalf;
    const float settle=kind.attack*sortie::kStrafeSettleS;
    const float least=kind.gunClose*2.6f,reach=GunReach(kind,arms),closeOut=kind.gunClose*1.5f;
    const float preferred=std::fmin(std::fmax(least,reach*0.9f),sortie::kStrafeLeadMost);
    if(!s.planned)PlanRun(j,kind,arms,preferred,closeOut);
    const float floorOver=s.floorOver+s.layer,levelY=mark+s.levelOver+s.layer;
    // Planned to close as near as its window's opening dive stays one it pitches into (sortie_plan.h ClosingLeast).
    const float planClose=sortie::ClosingLeast(half,preferred,strike::CloseLead(preferred,closeOut),floorOver);
    const float inHeight=s.level ? levelY :
                         mark+mapcmd::JetOver(sortie::ClosingHeight(half,settle,preferred,planClose,floorOver),j.high)+s.layer;
    // The field's turn: its hardest (maxG over its stores' mass), the S onto the lane it can fly.
    const float mass=j.burden.mass>1.0f ? j.burden.mass : 1.0f,hard=kind.maxG/mass;
    const float sharp=airbound::TurnRadius(kind.attack,std::sqrt(hard*hard>1.0f ? hard*hard-1.0f : 0.25f));
    const float relative[3]={pos[0]-l.at[0],0.0f,pos[2]-l.at[2]};
    const float cross=sortie::Dot2(relative,l.side);
    const float angle=std::atan2(sortie::Dot2(nose,l.side),sortie::Dot2(nose,l.dir));
    *speed=kind.attack;
    if(s.leg==strike::Leg::in) {
        if(ms-s.begun>2*sortie::kSearchMs) {   // held off its lane (its walls, its mates) this long: away all the same
            Done(j,"sortie: its strafe's line never reached",ms);
            Level(pos,nose,inHeight,want);
            return;
        }
        if(s.level) {   // level: the point its bombs' throw on, walking at its speed (the drones' and the old strafe's)
            s.strafeLead=flightplan::LevelThrow(s.levelOver+s.layer,kind.attack,sortie::kStrafeLeadMost);
            s.strafeClose=std::fmin(closeOut,s.strafeLead);
        } else {   // the leads from its height: its guns' reach opening, closing as near as its height lasts down to
            const float over=std::fmax(pos[1]-mark,floorOver*1.1f);
            s.strafeLead=sortie::ClosingLead(half,settle,over,preferred,sortie::kStrafeLeadMost,floorOver);
            s.strafeClose=sortie::ClosingFor(half,settle,s.strafeLead,over,strike::CloseLead(s.strafeLead,closeOut),floorOver);
        }
    }
    const strike::Leg was=s.leg;
    s.leg=strike::NextLeg(s.leg,along,half,settle,s.strafeLead,s.strafeClose);
    if(s.leg==strike::Leg::strafe && was==strike::Leg::in)
        Log("JET v=%p sortie: strafe settling, lead %.0f m closing to %.0f m from %.0f m up at %.0f m/s, %.0f m off at %.0f deg, "
            "%.0f m short of the line, %.1f s down a %.0f m line",j.Vehicle(),s.strafeLead,s.strafeClose,pos[1]-mark,
            Len(j.m.vel),cross,angle*180.0f/kPi,-half-along,
            s.level ? sortie::StrafeSeconds(half,kind.attack) : sortie::ClosingSeconds(half,s.strafeLead,s.strafeClose,kind.attack),
            2.0f*half);
    if(s.leg==strike::Leg::over) {
        Done(j,was==strike::Leg::in ? "sortie: made past its line's end, none of it left to strafe" : "sortie: marked strafe completed",ms);
        Run(j,pos,pos[1],600.0f,want);
        return;
    }
    if(s.leg==strike::Leg::in) {
        float to[3];strike::CourseVector(l.dir,l.side,strike::CaptureCourse(cross,sharp),to);
        Level(pos,to,inHeight,want);
        return;
    }
    // The point its nose is on: a level run's its throw on (held at the line's end once there); a dive's the line's
    // start while it settles (no fire), then walking down the line as it closes (strike::StrafePoint).
    const float point=s.level ? std::fmin(along+s.strafeLead,half) : strike::StrafePoint(along,half,s.strafeLead,s.strafeClose);
    for(int i=0;i<3;++i)s.shotPoint[i]=l.at[i]+l.dir[i]*point;
    s.locked=true;
    if(s.level) {   // level over its lane, its bombs let go along it (SortieFire), nothing aimed along the nose
        Run(j,pos,levelY,600.0f,want);
        *missileOk=j.t.target && !j.t.flyer && arms.missiles>0 && MissileReach(kind,arms)>0.0f;
        return;
    }
    s.strafing=true;
    StrafeNose(j,pos,nose,s.shotPoint,mark+floorOver-flightplan::kFloorDip,want);
    *gunsOk=strike::OnBand(along,s.strafeLead,half,cross,angle);
    *missileOk=j.t.target && !j.t.flyer && arms.missiles>0 && MissileReach(kind,arms)>0.0f;
}
}  // namespace

static_assert(static_cast<int>(SortiePass::gunRun)==spread::kPassGunRun &&
              static_cast<int>(SortiePass::missilePass)==spread::kPassMissilePass &&
              static_cast<int>(SortiePass::gunshipLap)==spread::kPassGunshipLap,"flight_spread.h's pass numbers are SortiePass's");
void SortieBegin(Jet& j,SortiePass pass,const float* mark,const float* pos,const float* heading,ULONGLONG ms,
                 const sortie::RunSpec& run,const spread::Place& place) noexcept {
    Sortie& s=j.sortie;
    s=Sortie{};
    s.pass=pass;s.begun=ms;s.phaseAt=ms;s.place=place;
    std::memcpy(s.mark,mark,12);
    const float explicitHeading[3]={run.x,0.0f,run.z};
    // Its own lane beside its flight's (flight_spread.h): where it came in abreast only orders them, never decides how
    // far apart (LineThrough's kMaxOffset clamp put the 70 m formation's outer two 10 m apart).
    // A line drawn: its lanes about the line itself (the band the map showed: spread::RunHalfWidth).
    s.line=spread::LaneLine(mark,pos,sortie::HasHeading(run) ? explicitHeading : heading,static_cast<int>(pass),place,
                            run.half>0.0f);
    s.runHalf=run.half;
    s.missileSeen=j.t.missileAt;
    Log("JET v=%p sortie: %s at (%.0f,%.0f,%.0f), slot %d of %d: its lane through (%.0f,%.0f)",j.Vehicle(),
        kPassNames[static_cast<int>(pass)],mark[0],mark[1],mark[2],place.slot,place.count,s.line.at[0],s.line.at[2]);
}


bool SortieStruck(const Jet& j,const void* object) noexcept {
    for(int i=0;i<j.sortie.struckCount;++i)if(j.sortie.struck[i]==object)return true;
    return false;
}

// A marked strafe (a gun run along a line) passes its targets in a few seconds: its missiles go on a sortie's dwell and
// gap, not the dogfight's 2.5 s each (which let at most one go a pass).
bool MarkedStrafe(const Sortie& s) noexcept { return s.pass==SortiePass::gunRun && s.runHalf>0.0f; }
ULONGLONG SortieLockMs(const Jet& j,ULONGLONG stock) noexcept {
    const SortiePass p=j.sortie.pass;
    return !j.sortie.done && (p==SortiePass::missilePass || MarkedStrafe(j.sortie)) ?
           sortie::kLockMs : stock;
}
ULONGLONG SortieMissileGapMs(const Jet& j,ULONGLONG stock) noexcept {
    const SortiePass p=j.sortie.pass;
    if(j.sortie.done)return stock;
    return p==SortiePass::missilePass || MarkedStrafe(j.sortie) ? sortie::kMissileGapMs : stock;
}

bool SortieGuide(Jet& j,const Kind& kind,const Arms& arms,const float* pos,const float* nose,float height,
                 ULONGLONG ms,float* want,float* speed,bool* gunsOk,bool* missileOk) noexcept {
    Sortie& s=j.sortie;
    if(s.pass==SortiePass::none || s.done)return false;
    const float along=sortie::Along(s.line,pos);
    const float mark=s.line.at[1];
    const bool ground=j.t.target && !j.t.flyer;
    s.strafing=false;s.locked=false;
    switch(s.pass) {
    case SortiePass::gunRun:
        // Every gun run is planned on a line (support_dispatch.cpp Plan: a click its least line along the way in), so its
        // jets fly it in straight; without one (a broken plan) it is not flown at all, never a dogfight's dive and lap.
        if(!(s.runHalf>0.0f)) {
            Log("JET v=%p sortie: a gun run without its line (half %.0f): not flown",j.Vehicle(),s.runHalf);
            Done(j,"sortie: no line to strafe",ms);
            Run(j,pos,height,600.0f,want);*speed=kind.attack;
            return true;
        }
        MarkedRun(j,kind,arms,pos,nose,along,ms,want,speed,gunsOk,missileOk);
        return true;
    case SortiePass::missilePass: {
        CountMissile(j);
        *speed=kind.attack;
        if((s.fired>0 && arms.missiles<=0) ||
           along>sortie::kPassBeyond || (along<0.0f && ms-s.begun>2*sortie::kSearchMs)) {
            Done(j,s.fired ? "sortie: its pass made" : "sortie: nothing to strike",ms);
            Run(j,pos,mark+mapcmd::JetOver(sortie::kMissilePassAlt,j.high),600.0f,want);
            return true;
        }
        const float toward=ground ? sortie::Along(s.line,j.t.aim)-along : 0.0f;
        const float to[3]={j.t.aim[0]-pos[0],j.t.aim[1]-pos[1],j.t.aim[2]-pos[2]};
        *gunsOk=j.t.target && Dot(to,nose)>0.0f && Len(to)<GunReach(kind,arms);
        if(ground && toward>200.0f && arms.missiles>0) {
            NoseOn(pos,j.t.aim,mark+120.0f,want);
            *missileOk=MissileReach(kind,arms)>0.0f;
        } else Run(j,pos,mark+mapcmd::JetOver(sortie::kMissilePassAlt,j.high),600.0f,want);
        return true;
    }
    case SortiePass::gunshipLap: {
        // Its own circle and shells (Circle, GunshipFire); counted only once on its circle round the mark.
        // Its deadline is its progress, not the lap's length (the Arsenal Bird's 600 m orbit at 25 m/s is some 150 s
        // round, the gunship's far less): kSearchMs*3 from the call to come onto its circle, then kSearchMs to sweep
        // each kLapProgress more of it (sortie_plan.h LapStalled).
        const float off[3]={pos[0]-s.line.at[0],0.0f,pos[2]-s.line.at[2]};
        if(Len(off)<1500.0f)sortie::LapStep(s.lap,s.line.at,pos,ms);
        const bool flown=sortie::LapDone(s.lap);
        const bool stalled=sortie::LapStalled(s.lap,s.begun,ms);
        if(!flown && !stalled)return false;
        // Away from this frame: the kind's own circle (Circle) would set its mode back to patrol (jet.cpp Guide).
        Done(j,flown ? "sortie: its lap flown" : s.lap.set ? "sortie: its lap stalled" : "sortie: never came onto its lap",ms);
        std::memcpy(want,nose,12);*speed=kind.attack;
        return true;
    }
    case SortiePass::airSweep: {
        // Its flyers are the dogfight's (Guide: Attack) and it circles the mark while it looks (Guide: Circle); here only
        // its way in and its end. A jet that cannot tell what it has (no seat read: no gun, no missile, no store) is not
        // taken as spent.
        const float toMark[3]={s.mark[0]-pos[0],0.0f,s.mark[2]-pos[2]};
        const bool over=sortie::SweepWithin(s.mark,pos,sortie::kSweepOver);
        const bool flyer=j.t.target && j.t.flyer;
        const bool known=arms.hasGun || arms.hasMissile || arms.storeCount>0;
        const bool wasOver=s.sweep.over,wasEngaged=s.sweep.engaged;
        const sortie::SweepEnd end=sortie::SweepStep(s.sweep,over,flyer,!known || AirRounds(arms)>0,s.begun,ms);
        if(s.sweep.over && !wasOver)Log("JET v=%p sortie: over the mark, %.1f s from its call",j.Vehicle(),
                                         static_cast<float>(ms-s.begun)*0.001f);
        if(s.sweep.engaged && !wasEngaged)Log("JET v=%p sortie: air sweep engaging %p, %.0f m off",j.Vehicle(),j.t.target,
                                               Len(toMark));
        if(end!=sortie::SweepEnd::none) {
            Done(j,SweepEndWhy(end),ms);
            std::memcpy(want,nose,12);*speed=kind.attack;
            return true;
        }
        if(flyer)return false;   // the dogfight (Guide: Attack)
        if(!s.sweep.over) {   // on its way in: straight at the mark at its attack speed
            Level(pos,toMark,height,want);
            *speed=kind.attack;
            return true;
        }
        return false;   // over the mark, looking (Guide: Circle round it)
    }
    default:
        return false;
    }
}

// An Arsenal Bird's M101 strafing her line while she circles (src/drone_strafe_logic.h; the decision board pr451-0315c863,
// 2026-11-30). Her gun drones (not the escorts: EscortsMother) fly straight runs down her marked line (her sortie's line
// and half; her lap has no line drawn: kDefaultHalf about the mark), each pair on its own lane kLaneGun apart (every
// other a layer up) so a bay's pairs never share one: opened away the reverse way first when the run in is short (a
// drone just out of her bays over the mark), then in straight onto the line, the strafe (the marked run's own lead,
// nose and band), and round again while her lap goes on. Its aim (Arm) is the strafe's point, as a marked run's.
// Flown where the drone is (the host or its native authority, as every jet's guidance): nothing on the wire.
bool DroneStrafe(Jet& j,const Kind& kind,const Arms& arms,const Jet& mother,const float* pos,const float* nose,
                 float* want,float* speed,bool* gunsOk,bool* missileOk) noexcept {
    DroneState& d=j.drone;
    const Sortie& lap=mother.sortie;
    j.sortie.strafing=false;
    // Her gun drones are her M101s (jet_internal.h: CarrierDrone(arsenalCarrier) is Body::m101Drone, asserted there).
    const bool on=d.slot>=0 && mother.role==Role::arsenal && !EscortsMother(j,mother) && kind.weapon==Weapon::guns &&
                  kind.flight==FlightModel::wing && lap.pass==SortiePass::gunshipLap && !lap.done &&
                  mother.phase!=jetphase::Phase::withdraw;
    if(d.observation.active)d.observation.Sample(j.seen,arms.guns,arms.gunHeld);
    if(!on) {
        EndDroneObservation(j,d.runs+1,false);
        if(d.runSet)Log("JET v=%p drone strafe over: %d run(s) down its mother's line",j.Vehicle(),d.runs);
        d.runSet=false;
        return false;
    }
    // Its lane: her line moved across by its pair's place (-2..2 lanes), every other lane a layer up.
    const int lane=(d.slot/2)%5;
    sortie::Line l=lap.line;
    const float across=static_cast<float>(lane-2)*spread::kLaneGun;
    l.at[0]+=l.side[0]*across;l.at[2]+=l.side[2]*across;
    const float layer=(lane&1) ? flightplan::kLayerGap : 0.0f;
    const float half=lap.runHalf>0.0f ? lap.runHalf : dronestrafe::kDefaultHalf;
    const float mark=l.at[1];
    const float settle=kind.attack*sortie::kStrafeSettleS,run=half+settle*0.5f;
    // This body carries the EDF jet gatling. Use its equipped range for the marked run;
    // the ordinary gun drone's attack profile otherwise plans against a different gun.
    const float least=kind.gunClose*2.6f,reach=arms.gunRange;
    const float preferred=std::fmax(least,reach*0.9f);
    const float inHeight=mark+mapcmd::JetOver(sortie::StrafeHeight(run,preferred),j.high)+layer;
    const float mass=j.burden.mass>1.0f ? j.burden.mass : 1.0f,hard=kind.maxG/mass;
    const float sharp=airbound::TurnRadius(kind.attack,std::sqrt(hard*hard>1.0f ? hard*hard-1.0f : 0.25f));
    const float along=sortie::Along(l,pos);
    const float relative[3]={pos[0]-l.at[0],0.0f,pos[2]-l.at[2]};
    const float cross=sortie::Dot2(relative,l.side);
    const float angle=std::atan2(sortie::Dot2(nose,l.side),sortie::Dot2(nose,l.dir));
    *speed=kind.attack;
    using dronestrafe::Leg;
    if(d.runLeg!=Leg::strafe || !d.runSet) {   // its lead from its height until its strafe begins, then held
        const float over=std::fmax(pos[1]-mark-layer,sortie::kStrafeFloor*1.1f);
        d.runLead=sortie::StrafeLead(run,over,least,sortie::kStrafeLeadMost);
    }
    if(!d.runSet) {
        d.runSet=true;d.runs=0;
        d.runLeg=dronestrafe::Begin(along,half,settle,d.runLead,sharp);
        Log("JET v=%p drone strafe: lane %d of its mother's line (%.0f m half), %.0f m along, %s",j.Vehicle(),lane-2,half,
            along,d.runLeg==Leg::in ? "in straight" : "opening first (too short a run in)");
    }
    const Leg was=d.runLeg;
    d.runLeg=dronestrafe::Next(d.runLeg,along,half,settle,d.runLead,kind.gunClose*1.5f,sharp);
    if(d.runLeg!=was) {
        if(d.runLeg==Leg::over)++d.runs;
        if(d.runLeg==Leg::strafe && Cfg().debug)d.observation.Begin(j.seen,arms.guns);
        if(d.runLeg==Leg::over)EndDroneObservation(j,d.runs,true);
        if(d.runLeg==Leg::strafe || d.runLeg==Leg::over || was==Leg::over)
            Log("JET v=%p drone strafe: %s (run %d), %.0f m along, %.0f m off at %.0f deg, lead %.0f m",j.Vehicle(),
                d.runLeg==Leg::strafe ? "strafing" : d.runLeg==Leg::over ? "run made" : "opening for the next run",
                d.runs+(d.runLeg==Leg::strafe ? 1 : 0),along,cross,angle*180.0f/kPi,d.runLead);
    }
    switch(d.runLeg) {
    case Leg::open: {
        const float back[3]={-l.dir[0],0.0f,-l.dir[2]},backSide[3]={-l.side[0],0.0f,-l.side[2]};
        float to[3];strike::CourseVector(back,backSide,dronestrafe::OpenCourse(cross,sharp),to);
        Level(pos,to,inHeight,want);
        return true;
    }
    case Leg::in: {
        float to[3];strike::CourseVector(l.dir,l.side,strike::CaptureCourse(cross,sharp),to);
        Level(pos,to,inHeight,want);
        return true;
    }
    case Leg::over:
        Level(pos,l.dir,inHeight,want);
        return true;
    case Leg::strafe:
        break;
    }
    const float point=std::fmin(along+d.runLead,half);
    for(int i=0;i<3;++i)j.sortie.shotPoint[i]=l.at[i]+l.dir[i]*point;
    j.sortie.strafing=true;
    StrafeNose(j,pos,nose,j.sortie.shotPoint,mark+layer+sortie::kStrafeFloor-flightplan::kFloorDip,want);
    *gunsOk=strike::OnBand(along,d.runLead,half,cross,angle);
    *missileOk=j.t.target && !j.t.flyer && arms.missiles>0 && MissileReach(kind,arms)>0.0f;
    return true;
}

void SortieFire(Jet& j,const unsigned char* v,const float* pos,const Arms& arms,ULONGLONG ms) noexcept {
    Sortie& s=j.sortie;
    // A gun run on a line drawn on the map lays its bombs along it; no other pass lets bombs go here.
    if(s.done || s.pass!=SortiePass::gunRun || !(s.runHalf>0.0f))return;
    if(s.bombWeapon) {
        for(int i=0;i<arms.storeCount;++i) {
            const Store& st=arms.stores[i];
            if(st.weapon!=s.bombWeapon || st.ammo>=s.bombAmmo)continue;
            s.fired+=s.bombAmmo-st.ammo;
            s.bombAt=ms;
            Log("JET v=%p sortie: %d bombs confirmed released",v,s.fired);
            break;
        }
        s.bombWeapon=nullptr;
    }
    const float mark=s.line.at[1];
    if(pos[1]-mark<sortie::kBombLeastAlt)return;   // its own bombs' blast
    // The bomb it would let go now and where that lands as the game flies it (StoreLands: the world's gravity, 14.7 m/s^2,
    // x the bomb's factor, its eject and the share of the jet's velocity it takes; the ground or a building under it). It
    // reckoned 9.8 m/s^2 onto the mark's height before (the user, 2026-11-27: 「炸弹也很难投中」): every bomb fell ~22%
    // sooner than it planned, ~300 m short from a 260 m level run at its speed, wide of a 150 m window.
    int bombs=0;
    for(int i=0;i<arms.storeCount;++i) {
        const Store& st=arms.stores[i];
        if(st.spec->role!=StoreRole::bomb || st.ammo<=0)continue;
        bombs+=st.ammo;
    }
    if(!bombs)return;
    const float half=s.runHalf;
    const ULONGLONG gap=sortie::LineBombGapMs(bombs+s.fired,Len(j.m.vel),half);
    if(s.fired && ms-s.bombAt<gap)return;
    // Racks can have different eject velocities. Only the first solution inside this lane fires.
    for(int i=0;i<arms.storeCount;++i) {
        const Store& bomb=arms.stores[i];
        if(bomb.spec->role!=StoreRole::bomb || bomb.ammo<=0)continue;
        float at[3],fall=0.0f;
        if(!StoreLands(bomb,kBombReach,at,&fall))continue;
        if(std::fabs(sortie::Along(s.line,at))>half)continue;
        const float offset[3]={at[0]-s.line.at[0],0.0f,at[2]-s.line.at[2]};
        if(std::fabs(sortie::Dot2(offset,s.line.side))>spread::kLaneHalfGun)continue;
        TriggerStore(bomb);
        s.bombWeapon=bomb.weapon;s.bombAmmo=bomb.ammo;
        return;
    }
}
}  // namespace jet
}  // namespace crew
