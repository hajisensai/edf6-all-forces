// npc_goal_logic.h offline (docs/feature-2026-12-14-npc-goal.md): the player's order over the squad's own goal, the
// goal back on release, the base's progress kept under an order, support / regroup with their hysteresis, the points
// in order. No game.
#include "npc_goal_logic.h"
#include <array>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace npcgoal;
using mapcmd::Order;
int checks=0;
void Check(bool ok,const char* what){++checks;if(!ok){std::fprintf(stderr,"FAIL %s\n",what);std::exit(1);}}

struct World {
    std::uint64_t ms=1000;
    float at[3]{};
    float power=400.0f;
    Friend friends[4]{};int nf=0;
    Group groups[kGroupsMost]{};int ng=0;
    bool escortAlive=false;float escortAt[3]{};
    Context Ctx() const {
        Context c;c.ms=ms;Copy(c.at,at);c.power=power;c.friends=friends;c.friendCount=nf;c.groups=groups;c.groupCount=ng;
        c.engaged=Engaged(groups,ng);c.escortAlive=escortAlive;Copy(c.escortAt,escortAt);
        return c;
    }
    // One enemy group `d` m off along +x from the squad (its nearest member there).
    void Enemy(float x,float z,float weight=4.0f) {
        Group& g=groups[ng++];g=Group{};g.at[0]=x;g.at[2]=z;g.weight=weight;g.nearest=Horiz(at,g.at);
    }
    void Clear(){ng=0;}
    void Refresh(){for(int i=0;i<ng;++i)groups[i].nearest=Horiz(at,groups[i].at);}
};
bool Step(State& s,World& w,std::uint64_t dt=kThinkMs){w.ms+=dt;return npcgoal::Step(s,w.Ctx());}

void PlayerFirst() {
    const float p[3]={100.0f,0.0f,0.0f};
    State s;SetBase(s,HoldBase(p));
    World w;
    Check(Step(s,w),"the first think picks a goal");
    Check(s.current.kind==Kind::hold && s.current.at[0]==100.0f,"a hold base: hold its point");
    const mapcmd::Command none{Order::none,{0,0,0}};
    const mapcmd::Command move{Order::move,{-50.0f,0.0f,10.0f}};
    Check(!PlayerDrives(none) && PlayerDrives(move),"only Order::none leaves it to the goal");
    const auto e=Effective(move,s.current);
    Check(e.order==Order::move && e.at[0]==-50.0f && e.at[2]==10.0f,"the player's order goes over the goal");
    const auto g=Effective(none,s.current);
    Check(g.order==Order::guard && g.at[0]==100.0f,"released: the goal's hold as a guard of its point");
    // Every kind's command.
    Goal k;k.at[0]=1;
    k.kind=Kind::follow;Check(CommandOf(k).order==Order::none,"follow: the default (Order::none)");
    k.kind=Kind::none;Check(CommandOf(k).order==Order::none,"none: the default");
    k.kind=Kind::advance;Check(CommandOf(k).order==Order::attackMove && CommandOf(k).at[0]==1.0f,"advance: an attack-move");
    k.kind=Kind::hunt;Check(CommandOf(k).order==Order::attackMove,"hunt: an attack-move");
    k.kind=Kind::support;Check(CommandOf(k).order==Order::attackMove,"support: an attack-move");
    k.kind=Kind::regroup;Check(CommandOf(k).order==Order::move,"regroup: a move (pushes on)");
    k.kind=Kind::escort;Check(CommandOf(k).order==Order::guard,"escort: a guard of the unit's position");
    // Between thinks nothing happens.
    Check(!npcgoal::Step(s,w.Ctx()),"no think before kThinkMs");
}

void FollowUnchanged() {
    State s;SetBase(s,FollowBase());
    World w;w.Enemy(30.0f,0.0f,10.0f);
    w.friends[0]={7,{50.0f,0.0f,0.0f},5.0f};w.nf=1;
    w.power=50.0f;Step(s,w);w.power=10.0f;   // heavy losses
    for(int i=0;i<5;++i)Step(s,w);
    Check(s.current.kind==Kind::follow && !s.regrouping,"a follow base follows whatever the battle (the recruited default)");
    Check(Effective({Order::none,{0,0,0}},s.current).order==Order::none,"...carried out as Order::none: as before goals");
}

void AdvanceInOrder() {
    const float pts[3][3]={{100,0,0},{200,0,0},{300,0,0}};
    State s;SetBase(s,AdvanceBase(pts,3,15.0f));
    World w;
    Step(s,w);
    Check(s.current.kind==Kind::advance && s.current.at[0]==100.0f,"advance: the first point");
    w.at[0]=95.0f;w.Enemy(100.0f,5.0f);
    Step(s,w);
    Check(s.base.next==0 && s.current.at[0]==100.0f,"at the point with an enemy group on it: not done");
    w.Clear();Step(s,w);
    Check(s.base.next==1 && s.current.kind==Kind::advance && s.current.at[0]==200.0f,"cleared: the next point");
    w.at[0]=290.0f;Step(s,w);
    Check(s.base.next==3 && s.current.kind==Kind::hold && s.current.at[0]==300.0f,"all done: it holds the last point");
}

void ProgressUnderOrder() {
    // The player moves it past the first two points; released, it goes on to the third, never back.
    const float pts[3][3]={{100,0,0},{200,0,0},{300,0,0}};
    State s;SetBase(s,AdvanceBase(pts,3,15.0f));
    World w;Step(s,w);
    const mapcmd::Command order{Order::move,{250.0f,0.0f,40.0f}};
    // Steps under the order: the squad walks there (the order drives it); the base's progress goes on.
    const float path[4]={60.0f,140.0f,210.0f,250.0f};
    for(float x:path) {
        w.at[0]=x;w.at[2]=x>200.0f ? 40.0f : 0.0f;Step(s,w);
        Check(Effective(order,s.current).order==Order::move,"under the order: the order drives");
    }
    Check(s.base.next==2,"the points gone by under the order are done (never walked back to)");
    const auto e=Effective({Order::none,{0,0,0}},s.current);
    Check(e.order==Order::attackMove && e.at[0]==300.0f,"released: on to the newest point");
}

void SupportAndHysteresis() {
    State s;SetBase(s,HoldBase(std::array<float,3>{0,0,0}.data()));
    World w;Step(s,w);
    Check(s.current.kind==Kind::hold,"holding");
    w.friends[0]={11,{150.0f,0.0f,0.0f},0.9f};w.nf=1;
    Step(s,w,kDwellMs);
    Check(s.current.kind==Kind::hold,"a friend under kSupportEnter: no support");
    w.friends[0].pressure=1.5f;Step(s,w);
    Check(s.current.kind==Kind::support && s.current.at[0]==150.0f && s.current.param==11,"a pressed friend in range: support");
    Check(Effective({Order::none,{0,0,0}},s.current).order==Order::attackMove,"support is an attack-move to the friend");
    // The pressure falls under enter but over leave: still supporting (hysteresis).
    w.friends[0].pressure=0.6f;Step(s,w,kDwellMs);
    Check(s.current.kind==Kind::support,"pressure between leave and enter: support kept");
    // Engaged on the way: kept too (it is fighting with them).
    w.Enemy(20.0f,0.0f);Step(s,w);
    Check(s.current.kind==Kind::support,"engaged while supporting: kept");
    w.Clear();
    w.friends[0].pressure=0.3f;Step(s,w,1000);
    // Under leave but within the dwell? The support began more than kDwellMs ago: back to the hold.
    Check(s.current.kind==Kind::hold,"pressure under leave: back to its base");
    // Pressure up again at once: the dwell holds the hold for kDwellMs.
    w.friends[0].pressure=2.0f;Step(s,w,1000);
    Check(s.current.kind==Kind::hold,"a switch within kDwellMs waits");
    Step(s,w,kDwellMs);
    Check(s.current.kind==Kind::support,"after the dwell: support");
    // Not entered while engaged itself.
    State t;SetBase(t,HoldBase(std::array<float,3>{0,0,0}.data()));
    World v;v.friends[0]={3,{100.0f,0.0f,0.0f},3.0f};v.nf=1;v.Enemy(30.0f,0.0f);
    Step(t,v);
    Check(t.current.kind==Kind::hold,"engaged itself: no support begun");
    // Too far: none.
    State u;SetBase(u,HoldBase(std::array<float,3>{0,0,0}.data()));
    World x;x.friends[0]={3,{kSupportRange+10.0f,0.0f,0.0f},3.0f};x.nf=1;
    Step(u,x);
    Check(u.current.kind==Kind::hold,"a friend beyond kSupportRange: not helped");
    // A follow base never supports.
    State f;SetBase(f,FollowBase());
    World y;y.friends[0]={3,{50.0f,0.0f,0.0f},3.0f};y.nf=1;Step(f,y);
    Check(f.current.kind==Kind::follow,"a follow base: no support");
}

void RegroupAndHysteresis() {
    const float hold[3]={0,0,0};
    State s;SetBase(s,HoldBase(hold));
    World w;w.at[0]=80.0f;w.power=400.0f;
    w.friends[0]={5,{-100.0f,0.0f,0.0f},0.1f};w.nf=1;
    Step(s,w);
    Check(s.current.kind==Kind::hold && s.ref==400.0f,"whole: holding, its reference its power");
    w.power=150.0f;Step(s,w);   // 0.375: over enter
    Check(s.current.kind==Kind::hold,"strength over kRegroupEnter: no regroup");
    w.power=130.0f;Step(s,w);   // 0.325
    Check(s.current.kind==Kind::regroup && s.current.at[0]==-100.0f,"strength under kRegroupEnter: regroup on the calm friend");
    Check(Effective({Order::none,{0,0,0}},s.current).order==Order::move,"regroup is a move");
    w.power=200.0f;Step(s,w);   // 0.5: between enter and leave
    Check(s.current.kind==Kind::regroup,"strength between enter and leave: still regrouping");
    // A pressed friend does not pull a regrouping squad.
    w.friends[1]={9,{60.0f,0.0f,0.0f},3.0f};w.nf=2;Step(s,w);
    Check(s.current.kind==Kind::regroup,"regrouping: no support");
    w.nf=1;
    // At the point, calm for kRegroupRestMs: regrouped, its reference rebased.
    w.at[0]=-95.0f;Step(s,w);
    Check(s.regrouping && s.restSince,"at its regroup point: resting");
    Step(s,w,kRegroupRestMs);
    Check(!s.regrouping && s.ref==200.0f && s.current.kind==Kind::hold && s.current.at[0]==0.0f,
          "rested: regrouped (reference rebased), back to its base");
    // Healed / merged back over leave while on the way: out at once.
    State t;SetBase(t,HoldBase(hold));World v;v.power=100.0f;Step(t,v);v.power=30.0f;Step(t,v);
    Check(t.current.kind==Kind::regroup,"regrouping");
    v.power=70.0f;Step(t,v);
    Check(t.current.kind==Kind::hold && !t.regrouping,"strength back over kRegroupLeave: base again");
    // No calm friend: the base's anchor.
    State u;const float far[3]={500,0,0};SetBase(u,HoldBase(far));World x;x.power=100.0f;Step(u,x);x.power=10.0f;Step(u,x);
    Check(u.current.kind==Kind::regroup && u.current.at[0]==500.0f,"no calm friend: regroup on its hold point");
}

void HuntAndIdle() {
    State s;   // no base: a free squad
    World w;w.at[0]=10.0f;
    Step(s,w);
    Check(s.current.kind==Kind::hold && s.current.param==kHome && s.homeSet && s.home[0]==10.0f,"nothing near: it holds where it stands");
    Check(Effective({Order::none,{0,0,0}},s.current).order==Order::guard,"its home held as a guard");
    w.Enemy(150.0f,0.0f);w.Enemy(-120.0f,0.0f);
    Step(s,w,kDwellMs);
    Check(s.current.kind==Kind::hunt && s.current.at[0]==-120.0f,"enemies within kHuntRange: hunt the nearest group");
    // The other group a little nearer now: the hunted one kept (kHuntKeep).
    w.at[0]=15.0f;w.groups[0].at[0]=140.0f;w.Refresh();Step(s,w);
    Check(s.current.at[0]==-120.0f,"the hunted group kept while within kHuntKeep of the nearest");
    // It moves under kRetargetM: not re-issued.
    w.groups[1].at[0]=-130.0f;w.Refresh();
    Check(!Step(s,w) && s.current.at[0]==-120.0f,"its centre moved under kRetargetM: same goal");
    w.groups[1].at[0]=-145.0f;w.Refresh();
    Check(Step(s,w) && s.current.at[0]==-145.0f,"moved kRetargetM or more: re-issued");
    // Wiped out; it falls idle where it is now (after the dwell).
    w.Clear();w.at[0]=-140.0f;Step(s,w,kDwellMs);
    Check(s.current.kind==Kind::hold && s.current.param==kHome && s.home[0]==-140.0f,"cleared: idle where it stands now");
    // Beyond kHuntRange: nothing hunted.
    State t;World v;v.Enemy(kHuntRange+50.0f,0.0f);Step(t,v);
    Check(t.current.kind==Kind::hold,"enemies beyond kHuntRange: not hunted");
}

void EscortAndBase() {
    State s;SetBase(s,EscortBase());
    World w;w.escortAlive=true;w.escortAt[0]=40.0f;
    Step(s,w);
    Check(s.current.kind==Kind::escort && s.current.at[0]==40.0f,"escort: guard round the unit");
    w.escortAt[0]=55.0f;Check(!Step(s,w),"the unit moved under kRetargetM: same goal");
    w.escortAt[0]=70.0f;Check(Step(s,w) && s.current.at[0]==70.0f,"moved on: re-issued");
    w.friends[0]={1,{20.0f,0.0f,0.0f},5.0f};w.nf=1;Step(s,w);
    Check(s.current.kind==Kind::escort,"an escort stays with its unit (no support)");
    w.nf=0;w.escortAlive=false;Step(s,w);
    Check(s.base.kind==Kind::hold && s.current.kind==Kind::hold && s.current.at[0]==70.0f,"its unit gone: a hold where it was last");
    // Base validity.
    Base b=HoldBase(std::array<float,3>{1,2,3}.data());Check(BaseValid(b),"a hold base is valid");
    b.kind=Kind::support;Check(!BaseValid(b),"support is no base");
    Base a;a.kind=Kind::advance;Check(!BaseValid(a),"an advance with no points is not");
    Check(BaseValid(Base{}) && BaseValid(FollowBase()) && BaseValid(HuntBase()),"none / follow / hunt bases");
}

void GroupSummary() {
    const float pos[5][3]={{100,0,0},{110,0,10},{-80,0,0},{105,0,-5},{-90,0,5}};
    const float weight[5]={1,3,1,1,1};
    const float self[3]={0,0,0};
    Group g[kGroupsMost];
    const int n=Groups(pos,weight,5,self,g,kGroupsMost);
    Check(n==2,"two groups");
    Check(g[0].weight==5.0f && g[0].nearest==100.0f,"the first group: its weights summed, its nearest member");
    Check(g[1].weight==2.0f && g[1].nearest==80.0f,"the second");
    Check(!Engaged(g,n),"nothing within kEngageRange");
    const float close[1][3]={{30,0,0}};const float one[1]={1};
    Group h[1];Check(Groups(close,one,1,self,h,1)==1 && Engaged(h,1),"one within kEngageRange: engaged");
    Check(Pressure(6.0f,3,false)==2.0f && Pressure(0.0f,0,true)==0.5f,"pressure: weight over members, hurt adds 0.5");
}
}  // namespace

int main() {
    PlayerFirst();
    FollowUnchanged();
    AdvanceInOrder();
    ProgressUnderOrder();
    SupportAndHysteresis();
    RegroupAndHysteresis();
    HuntAndIdle();
    EscortAndBase();
    GroupSummary();
    std::printf("npc_goal_logic: %d checks ok\n",checks);
    return 0;
}
