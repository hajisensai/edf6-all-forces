// The map's commands, their pure part (src/mapcmd.cpp drives it; tools/map_cmd_check.cpp checks it offline): the
// screen and the ground (projection, the ray under a screen point), the selection (a set of units: box, click, cycle)
// and what a key press does, the guard formation. No game, no Windows.
//  - The screen: the map's view-projection as the HUD draws with it (row vectors, hud.cpp Project): a unit's screen
//    point is its icon's, the ray under a screen point comes from the inverse (as hud.cpp CameraRay makes the centre's).
//    The map ray gives where that ray meets the ground or a roof; with no hit (past the world's edge, the sea) its
//    meeting with the level plane through the focus stands in (RayLevel).
//  - The selection (the user, 2026-10-06: "操作 需要一个框选吧"): a set of units. A left drag boxes them in (Ctrl too; Shift
//    adds), a left click (no drag) picks the unit under the pointer (Shift adds / takes it out) or, on empty ground,
//    clears; Tab / Shift+Tab (pad X) step through one unit at a time in a stable order and then ALL, wrapping.
//  - A command goes to every selected unit: guard (go to the point and fight round it), move / attack-move (go there,
//    then guard it), follow (the player), release (back to what the unit did before any command). One a frame; refused
//    with no selection, with no point (a point order) or online. Several units sent to one point stand round it in a
//    formation (Formation), not on one spot.
#pragma once
#include "screen_view.h"
#include <cmath>
#include <cstdint>

namespace mapcmd {
inline constexpr float kFormationSpacing=30.0f;
inline constexpr unsigned kMaxFormationUnits=96;
// none: the unit does what it did before any command (a call's own guard point or escort, a crewed heli's follow...).
// The squads' own (docs/npc-ai-design.md §6.2): engage (fight freely round where it stands, a wider reach), focus (every
// member on the marked enemy), board / dismount (the nearest friendly vehicle with room), dismiss (no longer the
// player's: it stays where it is and may not be recruited again for a while), recruit (the player's now).
// The RTS moves (the user, 2026-10-09: "m里面没办法让npc移动攻击，只有守点，如果npc在打怪，就没办法移动了"): move (go to
// the point whatever it is fighting, firing on the way, and guard it once there), attack-move (go there fighting what it
// meets on the way, then guard it). withdraw (transport_logic.h, the user 2026-10-09: "卡车之类的运输载具改成断剑那种操作方式"):
// a paired squad's transport leaves the field (a support vehicle: removed once out). dismount / dismountAll (the user,
// 2026-10-09: "下车是除了驾驶员，炮手等操作席都下车。全体下车是全部人"): DISMOUNT takes the squad's soldiers off the
// passenger seats only (its driver and gunners keep the vehicle going: LeavesSeat), DISMOUNT ALL every one of them.
// Appended: the values are the map command wire's (command_protocol.cpp).
// hold (the user, 2026-10-19: 「操作手感看看能不能再往rts进化进化」, RTS's H "hold position"): every unit guards the
// spot it stands on now, each its own (no formation round one point): the authority reads where its unit is.
// formation (2026-10-20, the map's T and its formation menu online: command protocol v7): a squad's formation set by the
// order's `param` (FormationParam below): a guarding squad's defence cycled or set, the march of the requester's own
// recruited squads set. No point; the authority reads each squad's state (guarding or marching) itself.
// The Broken Arrow set (the user, 2026-11-27: 「把指挥改成断箭的操作方式吧，全照抄」; command protocol v11):
//  - fastMove (F) retired 2026-11-27 (the user: 「感觉像是快速移动可以交给npc自己判断？」, command protocol v12): a plain
//    move judges for itself whether it pushes on or stops to fight (MoveRushes below); its wire value stays, refused;
//  - reverseMove (R): a move the tanks drive in reverse (npcpost.cpp: the tail onto the point, the front kept towards
//    where it came from); the others take it as a move;
//  - unloadAt (U + point): a move, then DISMOUNT ALL at the point (the queue's trailing order: Waypoints, Trail);
//  - holdFire (H): `param` 1 on / 0 off -- the unit aims but fires only once hurt (HoldsFire), a state not a place;
//  - altitude (V): `param` kAltitudeLow / kAltitudeHigh, the helicopters' and the jets' flight height;
//  - sprint (Z): the soldiers' dashes without their rest (Wing Diver / Fencer), the rollers' vanilla rolls along the
//    route (Ranger / Air Raider: npcai.cpp SprintRoll), the jets' afterburner, for kSprintMs;
//  - decoy (C): a jet's own decoys (flares) where it has them; no unit fakes one. smoke (X) retired 2026-11-27 with
//    the card's trim (no unit carries smoke of its own: it was never lit), its wire value stays, refused.
enum class Order : std::uint8_t { none, guard, follow, engage, focus, board, dismount, dismiss, recruit, move, attackMove, withdraw,
                                  dismountAll, hold, formation, fastMove, reverseMove, unloadAt, holdFire, altitude, sprint, smoke,
                                  decoy };
inline constexpr Order kLastOrder=Order::decoy;
// The orders kept only for their wire values (append-only): no key, button or unit takes them, the wire refuses them
// (command_protocol.cpp ValidRequest).
inline constexpr bool Retired(Order o) noexcept { return o==Order::fastMove || o==Order::smoke; }
// The seats a dismount empties, by the seat's role (npcai.cpp SeatPriority: 0 the driver's, 1 an armed seat, 2 a
// passenger's): DISMOUNT the passengers', DISMOUNT ALL every one.
inline constexpr int kSeatDriver=0,kSeatGunner=1,kSeatPassenger=2;
inline bool LeavesSeat(int seatRole,bool all) noexcept { return all || seatRole>=kSeatPassenger; }
inline bool DismountOrder(Order o) noexcept { return o==Order::dismount || o==Order::dismountAll; }
// DISMOUNT ALL's choices (test site #45, 2026-11-10: 「如何让某个角色单独下车」, #44: 「预设下车指令：全体下车只留司机等」; the
// map's ALL OUT button opens them as a menu, map_buttons.h DismountMenu). The order's `param` (command protocol v10):
// 0 every rider off (as before); kDismountKeepDriver set: every rider but the driver; with class bits too, only the riders
// of those classes, the driver kept (the vehicle stays driven). The class bits are npcai.cpp kSoldiers' order. DISMOUNT
// (the passengers) takes no param.
inline constexpr std::uint32_t kDismountKeepDriver=0x100u;
inline constexpr std::uint32_t kDismountRanger=1u,kDismountWingDiver=2u,kDismountFencer=4u,kDismountAirRaider=8u,kDismountClasses=0xFu;
inline bool DismountParamValid(Order o,std::uint32_t p) noexcept {
    if(o!=Order::dismountAll)return p==0;
    return p==0 || ((p&kDismountKeepDriver) && !(p&~(kDismountKeepDriver|kDismountClasses)));
}
// Whether a rider of class `cls` (0..3, npcai.cpp kSoldiers; -1 unknown) on a seat of `seatRole` gets off under the order.
inline bool DismountLeaves(int seatRole,bool all,std::uint32_t param,int cls) noexcept {
    if(!all)return LeavesSeat(seatRole,false);
    if(!(param&kDismountKeepDriver))return true;
    if(seatRole==kSeatDriver)return false;
    const std::uint32_t classes=param&kDismountClasses;
    return !classes || (cls>=0 && cls<4 && ((classes>>static_cast<unsigned>(cls))&1u));
}
// The orders that take the ground point under the pointer (and stand round it in a formation).
inline bool PointOrder(Order o) noexcept {
    return o==Order::guard || o==Order::move || o==Order::attackMove || o==Order::reverseMove || o==Order::unloadAt;
}
// The moves that walk / drive to their point and guard it once there (Arrive).
inline bool MoveOrder(Order o) noexcept {
    return o==Order::move || o==Order::attackMove || o==Order::reverseMove || o==Order::unloadAt;
}
// HOLD FIRE: a state of the unit (no place, no move): every kind of unit takes it.
inline bool StateOrder(Order o) noexcept { return o==Order::holdFire; }
// The orders that put a unit somewhere to stand: the point orders, and HOLD (its own spot).
inline bool PlaceOrder(Order o) noexcept { return PointOrder(o) || o==Order::hold; }
// Whether a vehicle unit (heli, jet, crawler, tank) takes `o`: the point orders, hold, follow and release; the squads take all.
inline bool VehicleOrder(Order o) noexcept { return o==Order::none || o==Order::follow || PlaceOrder(o) || StateOrder(o); }
// A vehicle's modules know one point order (their post / anchor): move, attack-move and hold (its own spot) reach it as
// guard. `reverses`: the module drives a reverse move as one (npcpost.cpp TankCommand): REVERSE MOVE reaches it as itself.
inline Order VehicleCommandOf(Order o,bool reverses=false) noexcept {
    return o==Order::reverseMove && reverses ? o : PlaceOrder(o) ? Order::guard : o;
}
// Whether an aircraft unit (heli, jet) takes `o`: a vehicle's orders and focus fire on the marked enemy (the user,
// 2026-10-09: "飞机没办法指定攻击目标"; jet.cpp / heli.cpp JetCommand / HeliCommand take it as a squad's focus).
inline bool AirOrder(Order o) noexcept { return VehicleOrder(o) || o==Order::focus || o==Order::altitude; }
// ALTITUDE's param, and the heights it sets: an aircraft's own height times the share (heli.cpp HeliHeightOf, jet.cpp).
inline constexpr std::uint32_t kAltitudeLow=0,kAltitudeHigh=1;
inline constexpr float kHeliHighShare=2.5f,kJetHighShare=2.0f;
// A jet's height `over` its point (its kind's, a sortie pass's run in) as ALTITUDE has it: high, kJetHighShare of it. Every
// height a jet flies its own way at takes it, its arrival and a sortie's run in as well (the user, 2026-11-27: 「入场的时候
// 高度和速度应该都可以随意调整」): only its kind's cruise took it, and a called jet held its height or its pass's.
inline constexpr float JetOver(float over,bool high) noexcept { return high ? over*kJetHighShare : over; }
// SPRINT: how long it lasts; the soldiers' dash rest share meanwhile (npcai.cpp WingDash / FencerMove), the jets' speed.
inline constexpr unsigned long long kSprintMs=12000;
inline constexpr float kSprintRestShare=0.2f,kAfterburnerSpeed=1.5f;
// HOLD FIRE (H): a unit holding fire aims as ever and fires only within kReturnFireMs of being hurt (its health down
// since the frame before: Hurt) -- "fire only when fired upon".
inline constexpr unsigned long long kReturnFireMs=10000;
inline bool Hurt(float hpWas,float hpNow) noexcept { return hpWas>0.0f && hpNow<hpWas; }
inline bool HoldsFire(bool on,unsigned long long sinceHurt) noexcept { return on && sinceHurt>=kReturnFireMs; }
// at: the point of a point order (on the ground). param: the formation order's (FormationParam), 0 for every other order.
struct Command { Order order; float at[3]; std::uint32_t param=0; };

// --- The line (RTS: a right drag lays its units along it, facing across it; Broken Arrow's) ---
// A point order's `param` (command protocol v11): 0 a ring formation round `at` (Formation), else kLineFlag with the
// line's length (whole metres, 15 bits) and the way its units face (16 bits of a turn, 0 = +z, a quarter = +x).
inline constexpr std::uint32_t kLineFlag=0x80000000u;
inline constexpr float kLineLeast=6.0f;        // m between two units on a line at least (a short drag: the line grows)
inline constexpr float kLineDragLeast=12.0f;   // m: a right drag shorter than this on the ground is a click
inline std::uint32_t LineParam(float heading,float length) noexcept {
    float t=heading/6.2831853f;t-=std::floor(t);
    const std::uint32_t h=static_cast<std::uint32_t>(t*65536.0f+0.5f)&0xFFFFu;
    const float l=length<1.0f ? 1.0f : length>32767.0f ? 32767.0f : length;
    return kLineFlag|(static_cast<std::uint32_t>(l+0.5f)<<16)|h;
}
inline bool IsLine(std::uint32_t p) noexcept { return (p&kLineFlag)!=0; }
inline float LineHeading(std::uint32_t p) noexcept { return static_cast<float>(p&0xFFFFu)*(6.2831853f/65536.0f); }
inline float LineLength(std::uint32_t p) noexcept { return static_cast<float>((p>>16)&0x7FFFu); }
// A point order's param: a line's (a length) or none.
inline bool LineParamValid(std::uint32_t p) noexcept { return !p || (IsLine(p) && LineLength(p)>=1.0f); }
// The line of a right drag from `a` to `b` (ground points), seen along `look` (the camera's level forward, x and z): its
// middle into `mid`, its param. Its units face across it, away from the eye (the side the drag's normal and `look` share).
inline std::uint32_t LineOf(const float* a,const float* b,const float* look,float* mid) noexcept {
    for(int i=0;i<3;++i)mid[i]=(a[i]+b[i])*0.5f;
    const float dx=b[0]-a[0],dz=b[2]-a[2],len=std::sqrt(dx*dx+dz*dz);
    float nx=dz,nz=-dx;   // a normal of the drag
    if(nx*look[0]+nz*look[1]<0.0f){nx=-nx;nz=-nz;}
    return LineParam(std::atan2(nx,nz),len);
}
// The way a line's units face (x, z of a unit vector).
inline void LineFacing(std::uint32_t p,float* fwd) noexcept { const float h=LineHeading(p);fwd[0]=std::sin(h);fwd[1]=std::cos(h); }
// Slot `i` of `k` units on the line `param` through `at`: spread evenly along it end to end (at least kLineLeast apart,
// the line longer then), one alone on its middle.
inline void LineSlot(int i,int k,const float* at,std::uint32_t param,float* out) noexcept {
    out[0]=at[0];out[1]=at[1];out[2]=at[2];
    if(k<=1)return;
    const float h=LineHeading(param),ax=std::cos(h),az=-std::sin(h);   // along the line: the facing turned a quarter
    float gap=LineLength(param)/static_cast<float>(k-1);
    if(gap<kLineLeast)gap=kLineLeast;
    const float off=(static_cast<float>(i)-static_cast<float>(k-1)*0.5f)*gap;
    out[0]+=ax*off;out[2]+=az*off;
}

// --- The formation order's parameter (Order::formation; command protocol v7 carries it in its own word) ---
// Its low byte: a guarding squad's defence -- 0 left as it is, kFormationCycle the next one (T), 1 + shape set (the menu);
// the next byte: the march of the requester's recruited squads -- 0 left as it is, 1 + shape set. The shapes are
// formation.h's (below 0xFE); the authority checks each one is a defence / a march (npcai.cpp SetGuardFormation).
inline constexpr std::uint32_t kFormationKeep=0,kFormationCycle=0xFF;
inline std::uint32_t FormationParam(int guard,int march) noexcept {   // guard: -1 keep, -2 cycle, else the shape; march: -1 keep
    const std::uint32_t g=guard==-2 ? kFormationCycle : guard>=0 && guard<0xFE ? static_cast<std::uint32_t>(guard)+1u : kFormationKeep;
    const std::uint32_t m=march>=0 && march<0xFE ? static_cast<std::uint32_t>(march)+1u : kFormationKeep;
    return g|(m<<8);
}
inline bool FormationCycles(std::uint32_t p) noexcept { return (p&0xFFu)==kFormationCycle; }
inline int FormationGuardShape(std::uint32_t p) noexcept {   // the defence set, -1 none (kept or cycled)
    const std::uint32_t g=p&0xFFu;
    return g==kFormationKeep || g==kFormationCycle ? -1 : static_cast<int>(g)-1;
}
inline int FormationMarchShape(std::uint32_t p) noexcept { const std::uint32_t m=(p>>8)&0xFFu; return m ? static_cast<int>(m)-1 : -1; }
// A formation order's param says something (a defence or a march) and nothing past its two bytes.
inline bool FormationParamValid(std::uint32_t p) noexcept { return !(p>>16) && (p&0xFFFFu)!=0 && ((p>>8)&0xFFu)!=kFormationCycle; }
// Any order's param valid for it (command_protocol.cpp ValidRequest): the formation's, DISMOUNT ALL's, a line's, the two
// switches' (HOLD FIRE on / off, ALTITUDE low / high); none for the rest.
inline bool OrderParamValid(Order o,std::uint32_t p) noexcept {
    if(o==Order::formation)return FormationParamValid(p);
    if(o==Order::dismountAll)return DismountParamValid(o,p);
    if(PointOrder(o))return LineParamValid(p);
    if(o==Order::holdFire || o==Order::altitude)return p<=1u;
    return p==0;
}

// --- The squads' moves under an order (npcai.cpp Drive), the player's command over the soldiers' own fight ---
// The user, 2026-10-09: "一个移动攻击是全消灭再走。一个移动攻击是先走次要消灭" -- the two RTS moves:
//  - forced (move, right click): every member walks to its place by the point before anything of its own (dodging,
//    falling back hurt, its combat spot); it still turns on and fires at what is in reach as it goes;
//  - fightFirst (attack-move, Z / G): the squad stops where it meets enemies and fights them with its own moves
//    (dodging, its combat spot) until the ground round it is clear, then walks on. The squad holds as one
//    (AttackMoveHolds), not each soldier on its own target, so it does not string out between those fighting and
//    those walking on;
//  - neither: the order's anchor as before (guard holds its point's radius, engage / focus their reach).
// A move (MOVE, REVERSE MOVE, UNLOAD AT) is either of the two by its squad's own judgement (MoveRushes, `rushes`); an
// attack-move always fights first (the player asked for the fight).
struct Pursuit { bool forced,fightFirst; };
inline bool JudgedMove(Order o) noexcept { return o==Order::move || o==Order::reverseMove || o==Order::unloadAt; }
inline Pursuit PursuitOf(Order o,bool rushes=true) noexcept {
    return Pursuit{JudgedMove(o) && rushes,o==Order::attackMove || (JudgedMove(o) && !rushes)};
}
// A move's own judgement (FAST MOVE retired, the user 2026-11-27: 「感觉像是快速移动可以交给npc自己判断？」): each squad
// on a move weighs its way every kMoveJudgeMs (npcai.cpp Drive, from its top) and either pushes on (rush: forced, firing
// at what is in reach as it walks, no stop) or stops to fight what it meets as an attack-move does, then walks on.
// In this order:
//  1. blocked -- an enemy within kMoveBlockM of the top on the way ahead (the cosine to it over kMoveAheadCos): it
//     fights (it cannot walk through it);
//  2. a long way -- more than kMoveRushFarM to the point: it pushes on (the fight is for when it is there);
//  3. under fire -- a member hurt within kMoveRushHurtMs: it pushes on (out of the fire, not stood in it);
//  4. the enemies ahead within kMoveThreatM weigh under kMoveRushThreat (a large one 3, npcai.cpp ThreatsNear): no
//     threat, it pushes on; else it fights.
// Once there it guards the point (Arrive), a guard's fight as ever.
inline constexpr unsigned long long kMoveJudgeMs=1000,kMoveRushHurtMs=3000;
inline constexpr float kMoveBlockM=20.0f,kMoveRushFarM=150.0f,kMoveThreatM=80.0f,kMoveRushThreat=3.0f,kMoveAheadCos=0.3f;
struct MoveSense { float left; bool blocked; unsigned long long sinceHurt; float threatAhead; };
inline bool MoveRushes(const MoveSense& m) noexcept {
    if(m.blocked)return false;
    if(m.left>kMoveRushFarM)return true;
    if(m.sinceHurt<kMoveRushHurtMs)return true;
    return m.threatAhead<kMoveRushThreat;
}
// An attack-move's squad holds to fight while any member had a target last frame or this one (`target`: what it looks
// for round itself, its leash plus its weapons' reach) -- the ground round it is clear when none has. A target none of
// them can shoot at (behind a wall, out of every weapon's reach) would hold it for ever: so it holds only while it fights,
// `sinceShot` ms since any member last fired, or for `grace` ms from the hold's start for the first shot. A squad past
// that walks on (firing on the way as a move does) and holds again at its next shot.
inline constexpr unsigned long long kAttackMoveGraceMs=8000;
inline bool AttackMoveHolds(bool target,unsigned long long sinceHold,unsigned long long sinceShot,
                            unsigned long long grace=kAttackMoveGraceMs) noexcept {
    return target && (sinceHold<grace || sinceShot<grace);
}
// Whether a member walks on to the order's point this frame (npcai.cpp Drive); `holds`: its squad's AttackMoveHolds.
inline bool Pursues(Pursuit p,bool holds) noexcept { return p.forced || (p.fightFirst && !holds); }
// A move / attack-move whose squad has reached its point (its top within `radius`, level) is a guard of that point from
// then on: the members hold round it and fight what comes, as a guard order does. Others stay as they are.
inline Order Arrive(Order o,float distance,float radius) noexcept {
    return MoveOrder(o) && distance<=radius ? Order::guard : o;
}
// The right mouse button let go without a drag on the map (RTS, Broken Arrow's, by what is under the pointer): with units
// selected, an enemy is attacked (focus fire on it), the player's own mark is followed (FOLLOW: an unrecruited squad is
// recruited by it, mapcmd.cpp), a friendly vehicle boarded (BOARD), else the ground is the move's point; nothing selected
// or nothing there: none (Order::none with `issue` false). An armed button's targeting is cancelled by it instead
// (mapcmd.cpp). With Shift the move is queued after the ones before it (Waypoints).
struct RightClick { bool issue; Order order; };
inline RightClick RightClickOrder(int selected,bool enemyUnder,bool pointOk,bool onPlayer=false,bool onVehicle=false) noexcept {
    if(selected<=0)return RightClick{false,Order::none};
    if(enemyUnder)return RightClick{true,Order::focus};
    if(onPlayer)return RightClick{true,Order::follow};
    if(onVehicle)return RightClick{true,Order::board};
    return RightClick{pointOk,Order::move};
}

// --- A squad's recruitment on the map ---
// A squad the map offers to recruit (its RECRUIT order lit, its panel row "free"): on foot and nobody's (no player's,
// no script's), not cooling down from a dismissal. A squad riding a vehicle (the plugin's real crews, a support's
// soldiers) is that vehicle's crew: no recruitment is offered for it (the user, 2026-10-09: "载具上的npc还标着可以招募
// 的标记"), its vehicle is the unit the map commands.
// `joinable`: a script's squad the stock would have let a player walk up to and join (no leader, its +0x540 set). With
// the stock walk-up gone (VanillaRecruit=0, the user 2026-10-11: "删了原版的率领npc机制，和指挥跟随重复了") the map's
// RECRUIT is the only way in, so a squad a mission waits for the player to take stays recruitable from the map.
inline bool OffersRecruit(bool ownedByPlayer,bool scripted,bool dismissed,bool riding,bool joinable=false) noexcept {
    return !ownedByPlayer && (!scripted || joinable) && !dismissed && !riding;
}

// --- The squad panel (the user, 2026-10-09: "小队太多了吧，怎么处理合适，感觉看不过来"; the log's mission had 37) ---
// Rows in the order a commander wants them (npcai.cpp SquadRows sorts by it, stable): the player's own squads, the free
// ones it may command or recruit, the ones riding a vehicle (their vehicles are the map's units), a script's last.
inline int SquadRank(bool recruited,bool scripted,bool riding) noexcept { return scripted ? 3 : riding ? 2 : recruited ? 0 : 1; }
// The roster lists the ones that take orders (rank 0-1, RosterListed); the riding and a script's are only counted.
inline bool RosterListed(int rank) noexcept { return rank<=1; }

// --- Where a unit's mark is drawn and clicked ---
// On its body (the user, 2026-10-09: "这个图标为什么要在npc的竖直顶上。直接在npc身上不好吗"): a soldier's or a ground
// vehicle's position is at its feet, so the mark is kBodyLift m up from it (a soldier's middle); a flying unit's on it.
inline constexpr float kBodyLift=1.2f;
inline void BodyPoint(const float* pos,bool air,float* out) noexcept {
    out[0]=pos[0];out[1]=pos[1]+(air ? 0.0f : kBodyLift);out[2]=pos[2];
}

// --- The screen and the ground ---
// The ray eye + t dir (t > 0) meeting the level plane at height y: true with `hit`.
inline bool RayLevel(const float* eye,const float* dir,float y,float* hit) noexcept {
    const float dy=dir[1];
    if(!(dy>1e-6f || dy<-1e-6f))return false;   // level (or NaN): it never meets the plane
    const float t=(y-eye[1])/dy;
    if(!(t>0.0f) || !std::isfinite(t))return false;
    for(int i=0;i<3;++i)hit[i]=eye[i]+dir[i]*t;
    return std::isfinite(hit[0]+hit[1]+hit[2]);
}

// A 4x4 inverse (Gauss-Jordan, partial pivoting); false when singular.
inline bool Invert4(const float* m,float* out) noexcept {
    float a[4][8];
    for(int r=0;r<4;++r)for(int c=0;c<8;++c)a[r][c]=c<4 ? m[r*4+c] : (c-4==r ? 1.0f : 0.0f);
    for(int c=0;c<4;++c) {
        int p=c;
        for(int r=c+1;r<4;++r)if(std::fabs(a[r][c])>std::fabs(a[p][c]))p=r;
        if(!(std::fabs(a[p][c])>=1e-12f))return false;
        if(p!=c)for(int k=0;k<8;++k){const float t=a[c][k];a[c][k]=a[p][k];a[p][k]=t;}
        const float d=a[c][c];
        for(int k=0;k<8;++k)a[c][k]/=d;
        for(int r=0;r<4;++r) {
            if(r==c)continue;
            const float f=a[r][c];
            for(int k=0;k<8;++k)a[r][k]-=f*a[c][k];
        }
    }
    for(int r=0;r<4;++r)for(int c=0;c<4;++c)out[r*4+c]=a[r][c+4];
    return true;
}

// The world point `p` on a `w` x `h` screen (pixels, y down) through view-projection `vp` (row vectors): false behind
// the eye. Off the screen still projects (a box test wants it to fail on its own).
inline bool Project(const float* vp,const float* p,float w,float h,float* sx,float* sy) noexcept {
    float c[4];
    crew::screenview::Clip(vp,p,1.0f,c);
    if(!(c[3]>1e-3f))return false;
    crew::screenview::Pixel(c[0]/c[3],c[1]/c[3],w,h,sx,sy);
    return std::isfinite(*sx+*sy);
}

// The ray under screen point (x, y): the eye (where clip w is 0, as hud.cpp CameraRay finds it) and a unit direction.
inline bool ScreenRay(const float* vp,float w,float h,float x,float y,float* eye,float* dir) noexcept {
    float inv[16];
    if(!(w>0.0f && h>0.0f) || !Invert4(vp,inv))return false;
    const float nx=(x-w*0.5f)/(w*0.5f),ny=(h*0.5f-y)/(h*0.5f);
    const float atEye[4]={0.0f,0.0f,1.0f,0.0f},ahead[4]={nx,ny,0.5f,1.0f};
    float e[4],a[4];
    for(int k=0;k<4;++k) {
        e[k]=atEye[0]*inv[k]+atEye[1]*inv[4+k]+atEye[2]*inv[8+k]+atEye[3]*inv[12+k];
        a[k]=ahead[0]*inv[k]+ahead[1]*inv[4+k]+ahead[2]*inv[8+k]+ahead[3]*inv[12+k];
    }
    if(!(std::fabs(e[3])>1e-9f) || !(std::fabs(a[3])>1e-9f))return false;
    for(int i=0;i<3;++i){eye[i]=e[i]/e[3];dir[i]=a[i]/a[3]-eye[i];}
    const float len=std::sqrt(dir[0]*dir[0]+dir[1]*dir[1]+dir[2]*dir[2]);
    if(!(len>1e-6f) || !std::isfinite(len))return false;
    for(int i=0;i<3;++i)dir[i]/=len;
    return std::isfinite(eye[0]+eye[1]+eye[2]);
}

// The pointer awaits the first rendered view: a map opens before that view exists. Resizing keeps its normalized
// position; callers cancel a drag when this returns true, because its starting corner was in the previous viewport.
struct PointerPosition { float x=0.0f,y=0.0f,w=0.0f,h=0.0f; bool placed=false; };
inline bool FitPointer(PointerPosition& p,float w,float h) noexcept {
    if(!(w>0.0f && h>0.0f) || !std::isfinite(w+h))return false;
    const bool changed=!p.placed || p.w!=w || p.h!=h;
    if(!changed)return false;
    p.x=p.placed ? p.x*w/p.w : w*0.5f;
    p.y=p.placed ? p.y*h/p.h : h*0.5f;
    p.x=std::fmax(0.0f,std::fmin(p.x,w-1.0f));p.y=std::fmax(0.0f,std::fmin(p.y,h-1.0f));
    p.w=w;p.h=h;p.placed=true;
    return true;
}
// Actual command input also selects the map's input source. Merely having a controller connected does not.
inline bool UsingPad(bool wasPad,bool mouseOrKey,bool padPress) noexcept {
    return mouseOrKey ? false : padPress ? true : wasPad;
}

// --- The selection ---
constexpr int kMaxSel=96;
struct Selection {
    int n=0;
    const void* id[kMaxSel]{};
    bool Has(const void* v) const noexcept { for(int i=0;i<n;++i)if(id[i]==v)return true;return false; }
    void Add(const void* v) noexcept { if(v && !Has(v) && n<kMaxSel)id[n++]=v; }
    void Remove(const void* v) noexcept { for(int i=0;i<n;++i)if(id[i]==v){id[i]=id[--n];return;} }
    void Clear() noexcept { n=0; }
};
// A unit as the selection sees it: its id and where its icon is on the screen (`on`: in front of the eye). `pick`: the
// map's box, click and cycle take it. A squad a mission script drives and a squad riding a vehicle are shown but not
// picked (the user, 2026-10-09: "总有一些我不能指挥的" -- a box over the field took 30 units of which none took an
// order; "坦克上的应该不能统一框选…怎么我在操作坦克还能操作里面的人" -- the crew's squad sits on its vehicle's icon and
// came along in every box). A riding squad is still picked from the squad panel (its row), for its dismount.
struct Mark { const void* id; float x,y; bool on; bool pick=true; };

inline int IndexOf(const void* const* ids,int n,const void* id) noexcept {
    for(int i=0;i<n;++i)if(ids[i]==id)return i;
    return -1;
}

// The selection still standing: the units no longer listed (gone, withdrawn, taken over by the player) dropped.
inline void Keep(Selection& s,const void* const* ids,int n) noexcept {
    for(int i=s.n-1;i>=0;--i)if(IndexOf(ids,n,s.id[i])<0)s.Remove(s.id[i]);
}
// Every listed unit selected (ALL, as the cycle names it): more than one, all of them.
inline bool IsAll(const Selection& s,int n) noexcept { return n>1 && s.n==n; }

// One `step` (+1 next, -1 previous) through ids[0..n) one unit at a time and then ALL, wrapping; from no selection (or a
// boxed one that is neither a single unit nor all) the first going forward, ALL going back.
inline void Cycle(Selection& s,const void* const* ids,int n,int step) noexcept {
    Keep(s,ids,n);
    if(n<=0){s.Clear();return;}
    const int all=n>1 ? n : -2;   // one unit: no ALL position
    const int span=n>1 ? n+1 : 1;
    int at=s.n==1 ? IndexOf(ids,n,s.id[0]) : IsAll(s,n) ? all : (step>0 ? -1 : span);
    at=((at+step)%span+span)%span;
    s.Clear();
    if(at==all)for(int i=0;i<n;++i)s.Add(ids[i]);
    else s.Add(ids[at]);
}

// A box (screen corners in any order): the units whose icon is inside it, added to the selection (`add`, Shift) or in
// its place.
inline void Box(Selection& s,const Mark* m,int n,float x0,float y0,float x1,float y1,bool add) noexcept {
    const float lx=x0<x1 ? x0 : x1,hx=x0<x1 ? x1 : x0,ly=y0<y1 ? y0 : y1,hy=y0<y1 ? y1 : y0;
    if(!add)s.Clear();
    for(int i=0;i<n;++i)if(m[i].on && m[i].pick && m[i].x>=lx && m[i].x<=hx && m[i].y>=ly && m[i].y<=hy)s.Add(m[i].id);
}

// The mark on the screen nearest (x, y) within `radius` px: its index, or -1. A unit's icon under a click, the enemy under
// the pointer (an enemy may have several marks: its lock points, each at its point and up its pin).
inline int Nearest(const Mark* m,int n,float x,float y,float radius) noexcept {
    int best=-1;
    float bestD2=radius*radius;
    for(int i=0;i<n;++i) {
        if(!m[i].on)continue;
        const float dx=m[i].x-x,dy=m[i].y-y,d2=dx*dx+dy*dy;
        if(d2<=bestD2){bestD2=d2;best=i;}
    }
    return best;
}

// A click at (x, y): the unit whose icon is nearest within `radius` px becomes the selection (`add`, Shift: it is added,
// or taken out when it is in); none there clears it (Shift: left as it is). A unit not picked (`pick` false) leaves the
// selection as it is: the caller says why it takes no order. The unit clicked, or nullptr.
// A picked unit in reach wins over one not picked nearer (a crew's squad sits on its vehicle's icon).
inline const void* Click(Selection& s,const Mark* m,int n,float x,float y,float radius,bool add) noexcept {
    int i=-1;
    float bestD2=radius*radius;
    for(int k=0;k<n;++k) {
        if(!m[k].on || !m[k].pick)continue;
        const float dx=m[k].x-x,dy=m[k].y-y,d2=dx*dx+dy*dy;
        if(d2<=bestD2){bestD2=d2;i=k;}
    }
    if(i<0) {
        const int other=Nearest(m,n,x,y,radius);
        if(other>=0)return m[other].id;
    }
    const void* best=i>=0 ? m[i].id : nullptr;
    if(!add)s.Clear();
    if(best && add && s.Has(best))s.Remove(best);
    else if(best)s.Add(best);
    return best;
}

// --- The keys ---
// The keys' presses this frame (edges).
// guard (G, pad Y) is an attack-move since 2026-10-09 (the user: "看看还有什么指令能砍一砍"): an attack-move turns
// into a guard of its point once there, so the two buttons were one; the key is kept.
// The Broken Arrow keys (2026-11-27) after them: R reverse move, U unload at a point (unloadNow: U twice, DISMOUNT ALL
// where it is), H hold fire, V altitude, Z sprint, C decoys, B back to base (WITHDRAW). F (fast move) and X (smoke) are
// gone with their orders (Retired).
struct Press { bool next,prev,guard,follow,release,engage,focus,board,dismount,dismiss,recruit,move,attackMove,dismountAll,withdraw,hold,
               reverseMove,unloadAt,unloadNow,holdFire,altitude,sprint,decoy,back,
               guardAt; };   // guardAt: the card's GUARD button armed and its point clicked (a guard there, not an attack-move)
// disabled: the plugin is off in its ini (Enabled=0; it was named `online` and shown as "offline only", which it never was).
enum class Refusal : std::uint8_t { none, noUnit, noPoint, disabled, noMark };
// What a frame's presses come to: a command to the selection (issue), or why not (why). The cycle (next / prev) has
// already moved the selection (Cycle).
struct Step { bool issue; Command cmd; Refusal why; };

// The order a frame's presses give (one at a time, in this order of precedence); false with none pressed.
inline bool Wanted(const Press& p,Order* o) noexcept {
    if(p.move)*o=Order::move;
    else if(p.guardAt)*o=Order::guard;
    else if(p.attackMove || p.guard)*o=Order::attackMove;
    else if(p.reverseMove)*o=Order::reverseMove;
    else if(p.unloadAt)*o=Order::unloadAt;
    else if(p.hold)*o=Order::hold;
    else if(p.follow)*o=Order::follow;
    else if(p.release)*o=Order::none;
    else if(p.engage)*o=Order::engage;
    else if(p.focus)*o=Order::focus;
    else if(p.board)*o=Order::board;
    else if(p.dismountAll)*o=Order::dismountAll;
    else if(p.dismount)*o=Order::dismount;
    else if(p.dismiss)*o=Order::dismiss;
    else if(p.recruit)*o=Order::recruit;
    else if(p.withdraw || p.back)*o=Order::withdraw;
    else if(p.unloadNow)*o=Order::dismountAll;
    else if(p.holdFire)*o=Order::holdFire;
    else if(p.altitude)*o=Order::altitude;
    else if(p.sprint)*o=Order::sprint;
    else if(p.decoy)*o=Order::decoy;
    else return false;
    return true;
}

// `marked`: an enemy is marked now (the focus order's target).
inline Step Decide(int selected,const Press& p,bool allowed,const float* point,bool pointOk,bool marked=true) noexcept {
    Step s{false,Command{Order::none,{0.0f,0.0f,0.0f}},Refusal::none};
    Order want=Order::none;
    if(!Wanted(p,&want))return s;
    if(!allowed)s.why=Refusal::disabled;
    else if(selected<=0)s.why=Refusal::noUnit;
    else if(PointOrder(want) && !pointOk)s.why=Refusal::noPoint;
    else if(want==Order::focus && !marked)s.why=Refusal::noMark;
    if(s.why!=Refusal::none)return s;
    s.issue=true;s.cmd.order=want;
    if(PointOrder(want))for(int i=0;i<3;++i)s.cmd.at[i]=point[i];
    return s;
}

// --- The formation ---
// Slot `i` of `k` units sent to guard `at`: one alone stands on the point; more stand in rings `spacing` m apart round
// it (6 on the first ring, 12 on the second, ...), the first ring's first slot ahead along +z. Level offsets only (the
// caller puts each slot on the ground).
inline void Formation(int i,int k,const float* at,float spacing,float* out) noexcept {
    out[0]=at[0];out[1]=at[1];out[2]=at[2];
    if(k<=1 || i<=0)return;   // slot 0: the point itself
    int ring=1,first=1;
    while(i>=first+6*ring){first+=6*ring;++ring;}
    const int onRing=6*ring,slot=i-first;
    const float a=6.2831853f*static_cast<float>(slot)/static_cast<float>(onRing);
    const float r=spacing*static_cast<float>(ring);
    out[0]+=std::sin(a)*r;out[2]+=std::cos(a)*r;
}

// --- RTS groups (the user, 2026-10-19: 「合并分组经常无效，分开也是，感觉你这个分组是不是和rts不太一样」) ---
// A group is what the player selected, nothing in the game: the native squads stay as they are. Ctrl+1..9 keeps the
// selection as group N (in its place), Ctrl+Shift+N adds the selection to group N, N selects group N (Shift: added to
// the selection), N pressed twice within kDoubleTapMs selects it and centres the map on it. The SPLIT / JOIN of the
// native follow trees (P / L) they replace changed nothing a player sees for the squads following them (the march lays
// all of them out as one formation round the player) and took the squad lowest in memory as the one joined.
inline constexpr int kGroups=9;
inline constexpr unsigned long long kDoubleTapMs=350;
enum class GroupAct : std::uint8_t { none, assign, append, recall, add, centre };
// What a number key's press does (`again`: the same key's second press within kDoubleTapMs, DoubleTap).
inline GroupAct GroupKey(bool ctrl,bool shift,bool again) noexcept {
    if(ctrl)return shift ? GroupAct::append : GroupAct::assign;
    if(shift)return GroupAct::add;
    return again ? GroupAct::centre : GroupAct::recall;
}
// The second press of the same key within `window` ms of the first (a third starts over).
struct Tap { int key=-1; unsigned long long at=0; };
inline bool DoubleTap(Tap& t,int key,unsigned long long ms,unsigned long long window=kDoubleTapMs) noexcept {
    const bool again=t.key==key && ms>=t.at && ms-t.at<=window;
    if(again){t.key=-1;t.at=0;}
    else{t.key=key;t.at=ms;}
    return again;
}
// A key's press this frame: not with Alt (Alt+Tab, Alt+Enter) nor Ctrl (Ctrl+Z), and none when they are let go first.
constexpr bool PlainPress(bool down,bool was,bool ctrl,bool alt) noexcept { return down && !was && !ctrl && !alt; }
// A pad button that does one thing tapped and another held (`holdMs`): tap on its release before then, hold once.
enum class TapHold : std::uint8_t { none, tap, hold };
struct Held { bool down=false,fired=false; unsigned long long since=0; };
inline TapHold StepHeld(Held& h,bool down,unsigned long long ms,unsigned long long holdMs) noexcept {
    if(down && !h.down){h.down=true;h.fired=false;h.since=ms;return TapHold::none;}
    if(down) {
        if(!h.fired && ms-h.since>=holdMs){h.fired=true;return TapHold::hold;}
        return TapHold::none;
    }
    const bool was=h.down && !h.fired;
    h=Held{};
    return was ? TapHold::tap : TapHold::none;
}
inline constexpr unsigned long long kPadHoldMs=600;   // a pad button held this long: its hold
// The pad's groups (no number keys there): the D-pad's up, right, down, left are groups 1-4; a tap selects (twice:
// centres), held kPadHoldMs it keeps the selection as that group. Its group index, -1 none.
inline int PadGroup(int dpad) noexcept { return dpad>=0 && dpad<4 ? dpad : -1; }

// A unit's kind for a double-click (RTS: every unit of the kind on the screen): its name up to " x" (a squad's
// "Ranger x4" is a Ranger squad whatever its count). True when `a` and `b` are one kind.
inline bool SameKind(const char* a,const char* b) noexcept {
    if(!a || !b)return false;
    for(int i=0;i<64;++i) {
        const bool endA=!a[i] || (a[i]==' ' && a[i+1]=='x'),endB=!b[i] || (b[i]==' ' && b[i+1]=='x');
        if(endA || endB)return endA && endB;
        if(a[i]!=b[i])return false;
    }
    return true;
}

// --- The roster (the user, 2026-11-27: 「左上角的小队也可以重新设计吧」; Broken Arrow's unit list) ---
// The squads grouped by class (a header each: its icon, squads and soldiers, health, the order most of them have; the
// arrow folds it), their rows under it; no line of text about the ones not listed.
inline constexpr int kRosterGroups=5;        // RANGER, WING DIVER, FENCER, AIR RAIDER, any other
inline constexpr int kRosterLinesMost=14;    // the headers and rows drawn at most (the legend keeps its room under it)
inline constexpr unsigned kRosterAllOpen=(1u<<kRosterGroups)-1;
// A squad's group by its name (npcai.cpp kClassWords; "RANGER" or "RANGER x4").
inline int SquadClass(const char* name) noexcept {
    constexpr const char* kWords[kRosterGroups-1]={"RANGER","WING DIVER","FENCER","AIR RAIDER"};
    for(int i=0;i<kRosterGroups-1;++i)if(SameKind(name,kWords[i]))return i;
    return kRosterGroups-1;
}
// A roster line: `row` the squad's (its index in the rows given), or its group's header, or the count of the rows left
// out (the lines ran out: groups folded show them again).
inline constexpr int kRosterHead=-1,kRosterMore=-2;
struct RosterLine { int group=-1; int row=kRosterHead; };
// The lines of the `n` rows of groups `cls` (each 0..kRosterGroups-1; -1 not listed), groups `open` (a bit a group)
// unfolded: a group's header, its rows if open, in the groups' order and the rows' within each; at most `most`, a
// header for every group first, and when rows are left out a last line for them (`hidden`: how many, may be null).
inline int RosterLines(const int* cls,int n,unsigned open,int most,RosterLine* out,int* hidden=nullptr) noexcept {
    int count[kRosterGroups]{},heads=0;
    for(int i=0;i<n;++i)if(cls[i]>=0 && cls[i]<kRosterGroups && !count[cls[i]]++)++heads;
    for(int pass=0;;++pass) {   // the second pass keeps a line for the rows left out
        int k=0,cut=0,budget=most-heads-pass;
        for(int g=0;g<kRosterGroups;++g) {
            if(!count[g])continue;
            if(k<most)out[k++]=RosterLine{g,kRosterHead};
            if(!((open>>g)&1u))continue;
            for(int i=0;i<n;++i)if(cls[i]==g) {
                if(budget>0 && k<most){out[k++]=RosterLine{g,i};--budget;}
                else ++cut;
            }
        }
        if(cut==0 || pass>0) {
            if(cut>0 && k<most)out[k++]=RosterLine{-1,kRosterMore};
            if(hidden)*hidden=cut;
            return k;
        }
    }
}
// A header's hit code (MapCommandRosterButtons): its group, and whether it is the fold arrow.
inline constexpr int kRosterFoldBit=0x10;
inline int RosterCode(int group,bool fold) noexcept { return group|(fold ? kRosterFoldBit : 0); }
// The order most of a group's rows have (the first of the most common; `orders` as Order values).
inline int CommonOrder(const int* orders,int n) noexcept {
    int best=0,most=0;
    for(int i=0;i<n;++i) {
        int k=0;for(int j=0;j<n;++j)k+=orders[j]==orders[i];
        if(k>most){most=k;best=orders[i];}
    }
    return best;
}
// Every unit on the screen of `kind[i]`'s kind as unit `at`'s (and its owner `owner[i]`), into the selection (`add`: added).
inline int SelectKind(Selection& s,const Mark* m,const char* const* kind,const int* owner,int n,int at,bool add) noexcept {
    if(at<0 || at>=n || !m[at].pick)return 0;
    if(!add)s.Clear();
    int k=0;
    for(int i=0;i<n;++i)if(m[i].on && m[i].pick && owner[i]==owner[at] && SameKind(kind[i],kind[at])){s.Add(m[i].id);++k;}
    return k;
}

// --- Tab: the sub-selection (Broken Arrow's) ---
// The selection's kinds (its units' kind names folded by SameKind, in the selection's order); Tab steps the active one
// through them and back to all (-1). The orders go to the active kind's units alone (mapcmd.cpp), the card shows it.
inline int NextSub(int active,int kinds) noexcept { return kinds<=1 ? -1 : active+1>=kinds ? -1 : active+1; }
inline int SubKinds(const char* const* kind,int n,const char** out,int most) noexcept {
    int k=0;
    for(int i=0;i<n;++i) {
        bool seen=false;
        for(int j=0;j<k && !seen;++j)seen=SameKind(out[j],kind[i]);
        if(!seen && k<most)out[k++]=kind[i];
    }
    return k;
}

// --- Shift-queued waypoints (RTS: Shift + right click, Shift + Z) ---
// A unit's points after the one it is on its way to: `issued` the order given it last (the Shift's, or the one it was on
// its way to when the first Shift came), the rest in `next`. Kept where the unit's AI runs, its authority (mapcmd.cpp
// MapCommandAuthority: the map's own Issue and a network request alike, command protocol v7's queued flag), and advanced
// by the scene's tick (every frame, whoever's map is open, whether the player lives): once the unit is within `reach`
// (level) of `issued`'s point the next is given; an order now that is not `issued` (another order given it, released, a
// module's own) drops the queue: the player took it over. A plain order (no Shift) registers nothing (Replace).
inline constexpr int kWaypointsMost=8;
struct Waypoints { bool active=false; Command issued{}; int n=0; Command next[kWaypointsMost]{}; };
inline float Level(const float* a,const float* b) noexcept {
    const float dx=a[0]-b[0],dz=a[2]-b[2];
    return std::sqrt(dx*dx+dz*dz);
}
inline constexpr float kSamePoint=5.0f;   // m: a module's order at its point within this is the one given
inline bool SameOrder(const Command& now,const Command& issued) noexcept {
    return PlaceOrder(issued.order) && PointOrder(now.order) && Level(now.at,issued.at)<=kSamePoint;
}
// UNLOAD AT's trailing order: once given (`w.issued` it), DISMOUNT ALL is next, before whatever was queued after it (a
// full queue loses its last).
inline void Trail(Waypoints& w) noexcept {
    if(w.issued.order!=Order::unloadAt)return;
    if(w.n==kWaypointsMost)--w.n;
    for(int i=w.n;i>0;--i)w.next[i]=w.next[i-1];
    w.next[0]=Command{Order::dismountAll,{w.issued.at[0],w.issued.at[1],w.issued.at[2]}};++w.n;
}
// Shift with `c` for a unit whose order now is `now` at `pos`: true when `c` is to be given now (nothing queued and the
// unit not on its way anywhere); else it is queued (false; a full queue keeps its first kWaypointsMost).
inline bool Enqueue(Waypoints& w,const Command& now,const float* pos,float reach,const Command& c) noexcept {
    if(w.active && SameOrder(now,w.issued)) {
        if(w.n<kWaypointsMost)w.next[w.n++]=c;
        return false;
    }
    if(PointOrder(now.order) && Level(pos,now.at)>reach) {   // on its way: that point first, then this one
        w=Waypoints{};w.active=true;w.issued=now;w.next[w.n++]=c;
        return false;
    }
    w=Waypoints{};w.active=true;w.issued=c;Trail(w);
    return true;
}
// A plain order (no Shift): the queue gone. Nothing is registered for it (but UNLOAD AT's trailing DISMOUNT ALL): a later
// Shift finds the unit on its way by its order now (Enqueue), so no unit sits in the table (and is looked up every frame)
// for an order with nothing after it.
inline void Replace(Waypoints& w,const Command& c) noexcept {
    w=Waypoints{};
    if(c.order==Order::unloadAt){w.active=true;w.issued=c;Trail(w);}
}
enum class QueueStep : std::uint8_t { idle, wait, give, done, dropped };
inline QueueStep Advance(Waypoints& w,const Command& now,const float* pos,float reach,Command* out) noexcept {
    if(!w.active)return QueueStep::idle;
    // An order given with no place (UNLOAD AT's DISMOUNT ALL) is done as it is given: the next at once.
    if(PlaceOrder(w.issued.order)) {
        if(!SameOrder(now,w.issued)){w=Waypoints{};return QueueStep::dropped;}
        if(Level(pos,w.issued.at)>reach)return QueueStep::wait;
    }
    if(!w.n){w=Waypoints{};return QueueStep::done;}
    *out=w.next[0];
    for(int i=1;i<w.n;++i)w.next[i-1]=w.next[i];
    --w.n;w.issued=*out;Trail(w);
    return QueueStep::give;
}

// --- A unit's identity that outlives its top (UnitRef) ---
// A squad is its members, not its leader: the map's RTS groups, its selection and the Shift queue hold every member's
// identity (an object and its control block, an ObjRef's pair) as well as the top's when they take it in, and find the
// squad again through any member still alive (the user, 2026-10-19: groups kept through a leader's death). A guest never
// sees the host's hand-over (npcai.cpp Succeed runs on the authority alone), but the native follow tree it replicates
// gives each living member's top (npcai.cpp NpcSquadTopOf): the squad's new top. A vehicle is its own object (no members).
struct UnitKey { const void* obj=nullptr; const void* ctrl=nullptr; };
inline bool SameKey(const UnitKey& a,const UnitKey& b) noexcept { return a.obj && a.obj==b.obj && a.ctrl==b.ctrl; }
inline constexpr int kUnitMembers=12;
struct UnitRef { UnitKey top{}; int n=0; UnitKey member[kUnitMembers]{}; };
// Whether `r` names `k` (its top, or one of its members).
inline bool Names(const UnitRef& r,const UnitKey& k) noexcept {
    if(SameKey(r.top,k))return true;
    for(int i=0;i<r.n;++i)if(SameKey(r.member[i],k))return true;
    return false;
}
// Where `r`'s unit is among the units listed now (`listed`, `n`): its top's index; else (its top dead, or out of the
// list) the index of the listed top of its first living member (`topOf(member, &top)`: false for a member dead or gone,
// true with that member's top now); -1 none listed. `alive` (may be null): whether any of it lives still -- a unit out
// of the list a while (a vehicle between drivers, soldiers out of this machine's update) comes back, a dead one does not.
// The top found is written back (`r.top`), so the next look starts from it.
template<class TopOf> int ResolveUnit(UnitRef& r,const UnitKey* listed,int n,TopOf topOf,bool* alive=nullptr) noexcept {
    if(alive)*alive=false;
    for(int i=0;i<n;++i)if(SameKey(listed[i],r.top)){if(alive)*alive=true;return i;}
    for(int m=-1;m<r.n;++m) {   // the old top first (it joined another squad: that one's top), then its members
        UnitKey top{};
        if(!topOf(m<0 ? r.top : r.member[m],&top))continue;
        if(alive)*alive=true;
        for(int i=0;i<n;++i)if(SameKey(listed[i],top)){r.top=top;return i;}
    }
    return -1;
}
// A unit's members taken in again (the squad grew, a member died): the ones it has now, the old ones it has not lost
// kept after them (they may be out of this machine's update a while), at most kUnitMembers.
inline void Remember(UnitRef& r,const UnitKey& top,const UnitKey* members,int count) noexcept {
    UnitRef next{};next.top=top;
    for(int i=0;i<count && next.n<kUnitMembers;++i)if(members[i].obj && !Names(next,members[i]))next.member[next.n++]=members[i];
    for(int i=0;i<r.n && next.n<kUnitMembers;++i)if(!Names(next,r.member[i]))next.member[next.n++]=r.member[i];
    r=next;
}
}  // namespace mapcmd
