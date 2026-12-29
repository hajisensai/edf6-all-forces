// The room's origin (src/streamworld_origin.h, streamworld_net.h kind shift, plugin_net_logic.h OriginTag) without the game:
//  - PlanShift: when, where to, what refuses it (something left outside the box, nothing gained), one axis alone;
//  - a straight flight of 500 km in the game's floats, the origin moved again and again: the flyer's world place, the blocks'
//    corners and the edits' ground exactly what they are without a shift (error 0); what is left behind within a float's step;
//  - a shell's landing (FarShellCall) is the same in world coordinates whatever the origin, and any member's window counts;
//  - one host and two guests, one of them late: the same origin, table and epoch; another run, epoch or a forged one refused;
//  - the epoch gate: a message of an older origin dropped, of a newer one kept until the shift is taken, in order; the
//    support protocol's positions moved instead.
#include "plugin_net_logic.h"
#include "streamworld_net.h"
#include "streamworld_anchor.h"
#include "streamworld_origin_limits.h"
#include "streamworld_journey.h"
#include "streamworld_shift_logic.h"
#include "nav_changes.h"
#include "support_protocol.h"
#include <cstdio>
#include <cstring>
#include <deque>
#include <random>
#include <vector>

using namespace crew::streamworld;
namespace net=crew::streamworld::net;
namespace pn=crew::plugin_net;
namespace {
int checks=0,failures=0;
#define CHECK(c) do{++checks;if(!(c)){++failures;std::printf("FAIL %s:%d %s\n",__FILE__,__LINE__,#c);}}while(0)
constexpr double kHalf=65636.0;

void NativeBattle() {
    namespace bw=crew::bigworld;
    CHECK(!ValidOrigin({0,0,0,96}) && !ValidOrigin({1,0,0,64}) &&
          !ValidOrigin({1,0,0,256}) && ValidOrigin({1,-8192,0,127}) && ValidOrigin({1,0,0,255}));
    const auto cross=[](double base,int sign) {
        OriginEpoch now{},next{};
        constexpr double rearX=-301.125,rearZ=1234.25;
        float rear=float(rearX);
        double half=base;
        unsigned grows=0,moves=0;
        for(int metres=0;metres<=510000;metres+=400) {
            Extent player;
            player.Add(sign*metres,0.);
            Extent all=player;
            all.Add(rearX,rearZ);all.Add(2020.,350.);
            const Field field{player.Reach(now.x,now.z),205,1200,false,230};
            const auto action=DecideBattle({player,true,false},field,all,now,{},half,24576,&next);
            if(action==Shift::kMove) {
                CHECK(next.epoch==now.epoch+1 && ValidOrigin(next) && next.battleBlocks>=now.battleBlocks);
                if(next.battleBlocks>now.battleBlocks){++grows;half=bw::BattleHalf(next.battleBlocks);}
                CHECK(KeepsIn(player,next.x,next.z,half) && KeepsIn(all,next.x,next.z,half));
                float delta[4];ShiftOffset(now,next,delta);
                rear+=delta[0];
                now=next;++moves;
            }
            CHECK(std::abs(rear+now.x-rearX)<.008 && all.Reach(now.x,now.z)<half);
            if(metres<=200000)CHECK(half<=bw::BattleHalf(bw::kBattleInner));
            Window w{{now.x,0,now.z},half,100.};
            CHECK(InWindow(w,BlockOf(rearX,rearZ)) && InWindow(w,BlockOf(sign*metres,0.)));
        }
        CHECK(grows>0 && moves>=3 && half>bw::BattleHalf(bw::kBattleInner) && half<=bw::BattleHalf(bw::kBattleMax));
    };
    cross(bw::kStreamHalf,1);cross(bw::kPlaceHalf,-1);
    // Shinjuku: with a 92-block box centred at 92160, a tank at -4
    // still fits but KeepInside leaves its tile at its OLD position.
    // Test every combination of sides and axes, including the tiles
    // a moving chassis can contact before the next sample.
    for(int axis=0;axis<2;++axis)for(int sign:{-1,1}) {
        const auto x=[&](double v){return axis ? 0. : sign*v;};
        const auto z=[&](double v){return axis ? sign*v : 0.;};
        Extent front;front.Add(x(95250.),z(95250.));
        Extent all=front;all.Add(x(-4.),z(-4.));
        OriginEpoch old{2,x(58368.),z(58368.),0},target;
        CHECK(DecideBattle({front,true,false},{36882.,42,0,false,0},all,old,{},
                           bw::kPlaceHalf,24576,&target)==Shift::kMove);
        const double reach=bw::BattleHalf(target.battleBlocks)-kShiftRoom;
        const auto key=BlockOf(x(-4.),z(-4.));
        for(int a=-1;a<=1;++a)for(int b=-1;b<=1;++b) {
            CHECK(std::abs(BlockOriginX(key)+a*kBlock-target.x)<=reach);
            CHECK(std::abs(BlockOriginZ(key)+b*kBlock-target.z)<=reach);
        }
    }
    // Two pilots on opposite edges require headroom but no lateral move.
    Extent split;split.Add(-60000,0);split.Add(60000,0);
    OriginEpoch next;
    CHECK(DecideBattle({split,true,false},{60000,12,1,false,4},split,{},{},kHalf,kShiftFrom,&next)==Shift::kMove);
    CHECK(next.x==0 && next.z==0 && next.battleBlocks>64);
    CHECK(DecideBattle({split,false,false},{60000,12,1,false,4},split,{},{},kHalf,kShiftFrom,&next)==Shift::kStay);
    CHECK(DecideBattle({split,true,false},{60000,12,1,true,4},split,{},{},kHalf,kShiftFrom,&next)==Shift::kStay);
    Extent front,allRows;
    front.Add(211000,0);allRows=front;allRows.Add(-80000,0);
    const OriginEpoch maxed{6,95232,0,127};
    CHECK(DecideBattle({front,true,false},{115768,3,45,false,1},allRows,maxed,{},
                       bw::BattleHalf(127),24576,&next)==Shift::kMove);
    CHECK(next.battleBlocks>127 && KeepsIn(allRows,next.x,next.z,bw::BattleHalf(next.battleBlocks)-2*kBlock));
    allRows.Add(480000.,0.);
    const OriginEpoch outer{7,145408,0,255};
    CHECK(DecideBattle({front,true,false},{65592,3,45,false,1},allRows,outer,{},
                       bw::BattleHalf(255),24576,&next)==Shift::kNoRoom);
}

void SplitBattle() {
    namespace bw=crew::bigworld;
    constexpr double outer=bw::BattleHalf(bw::kBattleMax);
    const OriginEpoch full{7,0.,0.,bw::kBattleMax};
    OriginEpoch next{};
    for(int a:{0,1})for(int sign:{-1,1}) {
        // Pilots spread on one axis, advancing together on the other:
        // a global maximum alone cannot see this gain.
        const auto add=[&](Extent& to,double u,double v){to.Add(a ? v : u,a ? u : v);};
        Extent players;
        add(players,255000,sign*254000.);
        add(players,-255000,sign*254000.);
        Extent all=players;
        all.Add(0,0);
        const Field moving{255000.,42,14,false,2};
        CHECK(DecideBattle({players,true,false},moving,all,full,{},outer,kShiftFrom,&next)==Shift::kMove);
        CHECK((a ? next.z : next.x)==0. && (a ? next.x : next.z)==sign*253952.);
        CHECK(next.battleBlocks==full.battleBlocks && all.Reach(next.x,next.z)<=kMaxSafeReach);
        const OriginEpoch at=next;
        CHECK(DecideBattle({players,true,false},moving,all,at,{},outer,kShiftFrom,&next)==Shift::kStay);

        // One player is 1.75 km farther out than the other. Snapping the
        // dominant axis would save under a kilometre and start ping-pong.
        // The pair's common direction should nonetheless be recentred.
        for(double along:{31000.,45000.,50000.})for(bool busy:{false,true}) {
            Extent pilots;
            add(pilots,-199000.,sign*(along-200.));
            add(pilots,200750.,sign*(along+200.));
            Extent group=pilots;group.Add(0.,0.);
            const Field groupField{pilots.Reach(0,0),busy ? 2 : 0,0,false,0};
            const bool due=along+200.>kShiftFrom*(busy ? kShiftUrgent : 1.);
            const auto action=DecideBattle({pilots,true,false},groupField,group,full,{},outer,kShiftFrom,&next);
            CHECK(action==(due ? Shift::kMove : Shift::kStay));
            if(!due)continue;
            CHECK((a ? next.z : next.x)==0. && std::abs((a ? next.x : next.z)-sign*along)<=kShiftStep*.5);
            CHECK(pilots.Side(1-a,a ? next.x : next.z)<=kShiftStep*.5+200.);
            CHECK(pilots.Reach(next.x,next.z)==pilots.Reach(0.,0.));
            const OriginEpoch saved=next;
            CHECK(DecideBattle({pilots,true,false},groupField,group,saved,{},outer,kShiftFrom,&next)==Shift::kStay);
        }
        // Both parties cross half a million metres and come home. The
        // rear remains active, with an incoming salvo. No epoch is
        // spent on the split axis or repeated at the same positions.
        OriginEpoch fly=full;
        unsigned recentres=0;
        for(int frame=0;frame<=2000;++frame) {
            const double along=sign*500.*(frame<1000 ? frame : 2000-frame);
            Extent pair;
            add(pair,-199000.,along-200.);add(pair,200750.,along+200.);
            Extent live=pair;live.Add(0.,0.);
            Field busy{pair.Reach(fly.x,fly.z),42,15,false,1};
            const auto action=DecideBattle({pair,true,false},busy,live,fly,{},outer,kShiftFrom,&next);
            if(action==Shift::kMove) {
                FlightBounds volley;volley.Cadence(.05);
                const float p[3]={static_cast<float>(-fly.x),52.f,static_cast<float>(-fly.z)};
                const float v[3]={-1500.f,0.f,1500.f},acc[3]={0.f,-9.8f,0.f};
                CHECK(volley.Add(fly,outer,p,v,acc,20.f));
                CHECK(ProtectFlight(live,pair,{},volley,fly,outer,next));
                CHECK(volley.sweep.Reach(next.x,next.z)<=outer-bw::kStreamMargin);
                CHECK(next.battleBlocks==bw::kBattleMax && next.epoch==fly.epoch+1);
                CHECK((a ? next.z : next.x)==0.);
                CHECK(pair.Side(1-a,a ? next.x : next.z)+kShiftGain<=pair.Side(1-a,a ? fly.x : fly.z));
                fly=next;++recentres;
                busy.reach=pair.Reach(fly.x,fly.z);
                CHECK(DecideBattle({pair,true,false},busy,live,fly,{},outer,kShiftFrom,&next)!=Shift::kMove);
            }
            CHECK(live.Reach(fly.x,fly.z)<=kMaxSafeReach);
            if(std::abs(along)<=250000.)CHECK(pair.Side(1-a,a ? fly.x : fly.z)<=kShiftFrom*kShiftUrgent);
        }
        CHECK(recentres>=10 && recentres<=14);
        // This axis is pinned by a rear anchor rather than by a second
        // player. At the last tier move the free axis without growing.
        Extent convoy;
        add(convoy,sign*200000.,-50000.);
        add(convoy,sign*200700.,-50400.);
        Extent convoyAll=convoy;add(convoyAll,-sign*255000.,0.);
        CHECK(DecideBattle({convoy,true,false},{200700.,3,8,false,2},convoyAll,full,{},outer,kShiftFrom,&next)==Shift::kMove);
        CHECK((a ? next.z : next.x)==0. && (a ? next.x : next.z)==-50176.);
        CHECK(convoyAll.Reach(next.x,next.z)<=kMaxSafeReach);
        // The rear can drive the decision too. A close observer keeps
        // its origin unless the maximum envelope has already been used.
        Extent viewer;viewer.Add(0,0);
        Extent squad=viewer;
        add(squad,sign*58000.,0.);
        CHECK(ContactPressure(squad,{},bw::kPlaceHalf));
        const Field still{0.,1,0,false,0};
        CHECK(DecideBattle({viewer,true,false},still,squad,{},{},bw::kPlaceHalf,kShiftFrom,&next)==Shift::kMove);
        CHECK(next.x==0. && next.z==0. && next.battleBlocks==92);
        CHECK(!ContactPressure(squad,next,bw::BattleHalf(next.battleBlocks)));
        add(squad,sign*258000.,0.);
        CHECK(DecideBattle({viewer,true,false},still,squad,full,{},outer,kShiftFrom,&next)==Shift::kMove);
        CHECK((a ? next.x : next.z)==0. && (a ? next.z : next.x)==sign*kShiftStep);
        CHECK(!ContactPressure(squad,next,outer));
        CHECK(DecideBattle({viewer,false,false},still,squad,full,{},outer,kShiftFrom,&next)==Shift::kStay);
        CHECK(DecideBattle({viewer,true,true},still,squad,full,{},outer,kShiftFrom,&next)==Shift::kStay);
        CHECK(DecideBattle({viewer,true,false},{0.,1,0,true,0},squad,full,{},outer,kShiftFrom,&next)==Shift::kStay);
        CHECK(DecideBattle({viewer,true,false},still,squad,full,viewer,outer,kShiftFrom,&next)==Shift::kNoRoom);
    }
    // A 720 km diagonal fits. Use an oblique path home to force one axis
    // to stay out while the other moves, including negative tile keys.
    for(int sx:{-1,1})for(int sz:{-1,1}) {
        OriginEpoch now{};
        double half=bw::kPlaceHalf;
        constexpr double side=720000./1.4142135623730951;
        unsigned moves=0;
        for(int i=0;i<=2400;++i) {
            const double u=(i<=800 ? i : i<1600 ? 800 : 2400-i)/800.;
            const double v=(i<=800 ? i : i<1600 ? 1600-i : 0)/800.;
            Extent player;player.Add(sx*side*u-12.,sz*side*v+4.);
            Extent all=player;all.Add(-830.,235.);all.Add(240.,-812.);
            const Field field{player.Reach(now.x,now.z),42,60,false,1};
            auto action=DecideBattle({player,true,false},field,all,now,{},half,24576.,&next);
            if(action==Shift::kMove) {
                CHECK(ValidOrigin(next) && next.epoch==now.epoch+1 && next.battleBlocks>=now.battleBlocks);
                if(next.battleBlocks)half=bw::BattleHalf(next.battleBlocks);
                now=next;++moves;
            }
            CHECK(all.Reach(now.x,now.z)<=half-kContactMargin);
            const Window w{{now.x,0,now.z},half,100.};
            CHECK(InWindow(w,BlockOf(player.lo[0],player.lo[1])) && InWindow(w,BlockOf(-830.,235.)));
        }
        CHECK(moves>6 && now.battleBlocks==bw::kBattleMax && std::abs(now.x)<36865. && std::abs(now.z)<36865.);
    }
}

void MotionObservations() {
    using swshift::MotionLink;
    constexpr std::uint32_t live=0x12003456u,other=0x73003456u;
    int first=0,second=0,actor=0;
    CHECK(swshift::BodyLink(&first,live,&first,live,live,&actor,true)==MotionLink::Listed);
    CHECK(swshift::BodyLink(&second,live,&second,live,live,&actor,false)==MotionLink::Unlisted);
    CHECK(swshift::BodyLink(&second,live,&second,live,live,nullptr,true)==MotionLink::NoOwner);
    CHECK(swshift::BodyLink(&first,live,&second,live,live,&actor,true)==MotionLink::Stale);
    CHECK(swshift::BodyLink(&first,live,&first,other,live,&actor,true)==MotionLink::Stale);
    CHECK(swshift::BodyLink(&first,live,&first,live,other,&actor,true)==MotionLink::Stale);
    CHECK(swshift::BodyLink(&first,live,nullptr,live,live,&actor,true)==MotionLink::Stale);
    CHECK(swshift::BodyLink(&first,0xffffffu,&first,0xffffffu,0xffffffu,&actor,true)==MotionLink::Stale);
    const float low[3]={-261220.f,-32768.f,-261220.f},upper[3]={261220.f,32768.f,261220.f};
    for(int axis:{0,2})for(int sign:{-1,1}) {
        float high[3]{},residual[3]{},by[3]{};
        float box[6]={3.f,2.f,3.f,-3.f,-3.f,-2.f};
        high[axis]=sign*220000.f;
        residual[axis]=-sign/256.f;
        by[axis]=sign*40960.f;
        box[axis]+=high[axis];box[axis ? 3 : 4]+=high[axis];
        swshift::Coverage record;
        CHECK(swshift::MotionCoverage(high,residual,box,by,low,upper,record));
        CHECK(record.before && record.after && record.residual==1./256. && record.room==260.+1./256. && record.boxRoom==257.);
        // In contact with an edge is still an overlap, even if the
        // expanded box projects beyond it. Moving completely out is not.
        by[axis]=sign*41220.f;
        CHECK(swshift::MotionCoverage(high,residual,box,by,low,upper,record));
        CHECK(record.before && record.after && record.room==1./256. && record.boxRoom== -3.);
        by[axis]=sign*41228.f;
        CHECK(swshift::MotionCoverage(high,residual,box,by,low,upper,record));
        CHECK(record.before && !record.after && record.room== -8.+1./256.);
        by[axis]=0.f;by[1]=33000.f;
        CHECK(swshift::MotionCoverage(high,residual,box,by,low,upper,record) && !record.after);
        residual[axis]=NAN;
        CHECK(!swshift::MotionCoverage(high,residual,box,by,low,upper,record));
        residual[axis]=0.f;box[5]=4.f;
        CHECK(!swshift::MotionCoverage(high,residual,box,by,low,upper,record));
    }
}

void FlightCoverage() {
    namespace bw=crew::bigworld;
    FlightBounds sweep;
    float p[3]={-58000.f,100.f,80.f},v[3]={-1200.f,-20.f,0.f},a[3]={180.f,-9.8f,-360.f};
    CHECK(sweep.Add({},bw::kPlaceHalf,p,v,a,.25f) && sweep.seen==1 && sweep.inside==1);
    CHECK(std::abs(sweep.sweep.lo[0]+58040.45)<1e-6 && std::abs(sweep.sweep.hi[1]-80.65)<1e-6);
    FlightBounds slow;slow.Cadence(.05);
    CHECK(slow.Add({},bw::kPlaceHalf,p,v,a,120.f));
    CHECK(std::abs(slow.sweep.lo[0]+58241.8)<1e-6 && std::abs(slow.sweep.hi[1]-203.6)<1e-6);
    slow.Cadence(.001);CHECK(slow.seconds==2./60.);
    slow.Cadence(1.);CHECK(slow.seconds==.5);
    Extent player;player.Add(40000.,0.);
    Extent all=player;all.Add(0.,0.);
    OriginEpoch next{1,39936.,0.,0};
    CHECK(ProtectFlight(all,player,{},sweep,{},bw::kPlaceHalf,next));
    CHECK(next.x==39936. && next.battleBlocks==96 && ValidOrigin(next));
    CHECK(sweep.sweep.Reach(next.x,next.z)<=bw::BattleHalf(next.battleBlocks)-bw::kStreamMargin);
    // At the final tier a rear shot competes with a forward player.
    // Preserve both on the nearest permitted lattice point.
    constexpr double outer=bw::BattleHalf(bw::kBattleMax);
    const OriginEpoch full{7,1024.,-2048.,bw::kBattleMax};
    player.Add(255000.,0.);all.Include(player);
    FlightBounds remote;p[0]=-240000.f;
    CHECK(remote.Add(full,outer,p,v,a,.25f));
    CHECK(std::abs(remote.sweep.lo[0]-full.x+240040.45)<1e-6);
    next={8,254976.,-2048.,bw::kBattleMax};
    CHECK(ProtectFlight(all,player,{},remote,full,outer,next));
    CHECK(next.x==full.x+20480. && next.z==full.z && all.Reach(next.x,next.z)<=kMaxSafeReach);
    CHECK(remote.sweep.Reach(next.x,next.z)<=outer-bw::kStreamMargin);
    p[0]=-261120.f;
    CHECK(remote.Add(full,outer,p,v,a,.25f) && remote.sweep.lo[0]==full.x-261120.);
    CHECK(!ProtectFlight(all,player,{},remote,full,outer,next));
    p[0]=300000.f;
    CHECK(remote.Add(full,outer,p,v,a,.25f) && remote.seen==3 && remote.inside==2);
    p[0]=NAN;
    CHECK(!remote.Add(full,outer,p,v,a,1.f));
    p[0]=0.f;a[2]=INFINITY;
    CHECK(!remote.Add(full,outer,p,v,a,1.f));
}

void SweepEndpoints() {
    constexpr float dt=1.f/60.f;
    // Layout from +B80 through +BBF followed by per-type storage.
    // A delayed sweep starts at the previous contact dispatch, not
    // at the current centre. Copying the centre would drop a segment.
    for(unsigned mode:{0u,1u,2u,3u,0xFFFFFFFFu})for(int axis:{0,2})for(int sign:{-1,1}) {
        float data[20]={-256014.25f,12.5f,93.125f,1.f,96.f,0.f,72.f,0.f,0.f,-9.8f,0.f,0.f,
                        -256018.25f,12.515625f,90.125f,1.f,3.f,4.f,5.f,6.f};
        float saved[20];std::memcpy(saved,data,sizeof data);
        float delta[4]{};delta[axis]=sign*1024.f;
        const auto moved=swshift::MoveRound(data,data+12,mode,delta);
        CHECK(moved.history==(mode<=2u));
        CHECK(moved.currentError<.008 && moved.historyError<.008 && moved.spanError<.016);
        CHECK(data[axis]==saved[axis]+delta[axis]);
        CHECK(data[axis+12]==saved[axis+12]+(mode<=2u ? delta[axis] : 0.f));
        CHECK(!std::memcmp(saved+3,data+3,9*sizeof(float)) && !std::memcmp(saved+15,data+15,5*sizeof(float)));
        if(mode==0u) {
            const double direction=data[axis]+double(data[axis+4])*dt-data[axis+12];
            const double previous=saved[axis]+double(saved[axis+4])*dt-saved[axis+12];
            CHECK(std::abs(direction-previous)<.016);
            CHECK(std::abs(data[axis]+double(data[axis+4])*dt-saved[axis+12]-previous)>1023.9);
        }
        delta[axis]=-delta[axis];
        swshift::MoveRound(data,data+12,mode,delta);
        CHECK(!std::memcmp(data,saved,sizeof data));
    }
    float first[4]={1,2,3,1},second[4]={4,5,6,1},by[4]={1024,0,-1024,0};
    std::vector<float*> cores{second,first,second,first,first};
    swshift::UniqueCores(cores);CHECK(cores.size()==2);
    for(auto* core:cores)CHECK(!swshift::MoveRound(core,core,0,by).history);
    CHECK(first[0]==1025.f && second[0]==1028.f && first[2]==-1021.f && second[2]==-1018.f);
    // Guard the entire unfinished sweep even when the current round
    // has already passed the rear side of the old contact window.
    const float pos[]={-61000.f,0.f,0.f},from[]={-61436.f,0.f,10.f},v[]={6000.f,0.f,0.f},acc[3]{};
    FlightBounds flight;
    CHECK(flight.Add({},crew::bigworld::kPlaceHalf,pos,v,acc,1.f,from));
    CHECK(flight.seen==1 && flight.inside==1 && flight.sweep.lo[0]==-61437. && flight.sweep.hi[1]==11.);
}

void LastTierCoverage() {
    namespace bw=crew::bigworld;
    constexpr double half=limits::kHalf;
    static_assert(limits::kAnchorCells==253 && limits::kGuaranteed==516096.);
    // Shinjuku's measured spawn and rear envelope, enlarged slightly
    // for a chassis and residual position. The former centre bound
    // stopped these passes even though the complete neighbourhood fit.
    for(int axis:{0,1})for(int sign:{-1,1}) {
        const auto add=[&](Extent& e,double u,double v){e.Add(axis ? v : u,axis ? u : v);};
        const auto key=[&](double u,double v){return axis ? BlockOf(v,u) : BlockOf(u,v);};
        OriginEpoch now{9,axis ? 0. : sign*256000.,axis ? sign*256000. : 0.,255};
        unsigned changes=0;
        for(int frame=0;frame<=180;++frame) {
            const double distance=480000.+400.*(frame<=90 ? frame : 180-frame);
            const double along=sign*distance-12.;
            Extent player;add(player,along,4.);
            Extent actors=player;
            add(actors,-830.125,-330.375);add(actors,260.125,560.);
            limits::Contacts held;
            held.AddActors(actors);
            held.AddTile({-2,-2},false);held.AddTile({1,1},false);
            const Field field{player.Reach(now.x,now.z),42,62,false,1};
            OriginEpoch next;
            if(limits::Needed(now,half,player,actors)) {
                const auto answer=limits::Plan(player,held.anchors,field,now,24576.,next);
                CHECK(answer!=Shift::kNoRoom);
                if(answer==Shift::kMove) {
                    CHECK(ValidOrigin(next) && next.epoch==now.epoch+1 && next.battleBlocks==255);
                    ++changes;now=next;
                }
            }
            CHECK(limits::CanStand(now,half,player.lo[0],player.lo[1]));
            CHECK(KeepsIn(held.anchors,now.x,now.z,half));
            if(frame!=90)continue;
            CHECK(actors.Reach(now.x,now.z)>kMaxSafeReach);
            CHECK((axis ? now.z : now.x)==(sign>0 ? 257024. : -258048.));
            const Window window{{now.x,0.,now.z},half,bw::kStreamMargin};
            for(const auto& centre:{key(along,4.),key(-830.125,-330.375),key(260.125,560.)}) {
                for(int x=-2;x<=2;++x)for(int z=-2;z<=2;++z) {
                    const BlockKey k{centre.x+x,centre.z+z};
                    CHECK(InWindow(window,k));
                    if(std::abs(x)<2 && std::abs(z)<2) {
                        CHECK(std::abs(BlockOriginX(k)-now.x)<=half-kShiftRoom);
                        CHECK(std::abs(BlockOriginZ(k)-now.z)<=half-kShiftRoom);
                    }
                }
            }
            // With one axis fully occupied, the optional witness can
            // still use the other axis while every sweep is covered.
            FlightBounds shots;
            const float p[3]={static_cast<float>(-now.x),42.f,static_cast<float>(-now.z)};
            const float v[3]={120.f,0.f,100.f},a[3]={0.f,-9.8f,0.f};
            CHECK(shots.Add(now,half,p,v,a,3.f));
            Extent bodies=actors;add(bodies,along+sign*60.,7.);
            const Extent required=held.Required(bodies,shots.completeSweep);
            CHECK(limits::Observe(now,required,shots,player,field,24576.,next));
            CHECK((axis ? next.z : next.x)==(axis ? now.z : now.x));
            CHECK(std::abs(next.x-now.x)+std::abs(next.z-now.z)==kBlock);
            CHECK(KeepsIn(required,next.x,next.z,half));
            // A moving body or an incoming shot can veto that exact
            // candidate. Neither is clipped at the previous boundary.
            Extent blocked=bodies;
            add(blocked,(axis ? now.z : now.x)-sign*(limits::kRoom+.25),4.);
            CHECK(limits::Plan(player,held.Required(blocked,shots.completeSweep),field,now,24576.,next)==Shift::kNoRoom);
            FlightBounds returning;
            float approach[3]{},velocity[3]{};
            approach[axis*2]=-sign*262000.f;velocity[axis*2]=sign*120000.f;
            CHECK(returning.Add(now,half,approach,velocity,a,30.f) && returning.inside==1);
            CHECK(returning.completeSweep.Reach(now.x,now.z)>half);
            CHECK(limits::Plan(player,held.Required(bodies,returning.completeSweep),field,now,24576.,next)==Shift::kNoRoom);
            auto more=held;
            more.AddTile(key(sign>0 ? -1024.25 : 1024.25,0.),true);
            CHECK(limits::Plan(player,more.anchors,field,now,24576.,next)==Shift::kNoRoom);
        }
        CHECK(changes==1);
    }
    // The cell count theorem works for signed grid keys far from
    // geographical zero. An additional cell is genuinely impossible.
    for(int left:{-90000,-1025,-2,-1,0,1,133,120003})for(double sub:{0.,.0625,726.5,1023.9375}) {
        const double x=left*kBlock+sub;
        Extent pair;pair.Add(x,0);pair.Add(x+limits::kGuaranteed,0);
        limits::Contacts held;held.AddActors(pair);
        const OriginEpoch current{1,(left+252)*kBlock,0.,255};
        CHECK(KeepsIn(held.anchors,current.x,0.,half));
        CHECK(limits::CanStand(current,half,x,0.) && limits::CanStand(current,half,x+limits::kGuaranteed,0.));
        CHECK(!limits::CanStand(current,half,(left+505)*kBlock,0.));
        held.AddTile(BlockOf((left+505)*kBlock,0.),true);
        OriginEpoch next;
        CHECK(limits::Plan(pair,held.anchors,{258048.,5,6,false,1},current,kShiftFrom,next)==Shift::kNoRoom);
    }
    limits::Bodies bodies;
    const OriginEpoch current{7,0.,0.,255};
    float centre[3]={-259172.f,5.f,0.f},residual[3]={-1.f/256.f,0.f,0.f};
    float low[3]={-259172.f,4.f,-1.f},high[3]={-259170.f,6.f,1.f};
    CHECK(bodies.Include(current,centre,residual,low,high,false));
    CHECK(!KeepsIn(bodies.bounds,0.,0.,half) && bodies.moving==1);
    centre[0]=NAN;
    CHECK(!bodies.Include(current,centre,residual,low,high,false));
    centre[0]=0.;low[0]=-259173.f;
    limits::Bodies groups;
    CHECK(groups.Include(current,centre,residual,low,high,true));
    CHECK(groups.boxes==1 && !KeepsIn(groups.bounds,0.,0.,half));
    CHECK(groups.Include(current,centre,residual,low,high,false,true));
    CHECK(groups.attached==1 && !groups.moving);
    CHECK(!limits::Needed({1,0.,0.,127},bw::BattleHalf(127),groups.bounds,groups.bounds));
}

void LastTierHeadings() {
    unsigned routes=0;
    for(double metres:{320000.,480000.,500000.,510000.,512000.,516000.,600000.,700000.,720000.,728000.})
        for(int heading=0;heading<360;++heading) {
            const double radians=heading*3.14159265358979323846/180.;
            const double x=metres*std::cos(radians),z=metres*std::sin(radians);
            if((std::max)(std::abs(x),std::abs(z))>ProbeRequest::kAxisMetres+.0001)continue;
            ++routes;
            const double px=x-12.,pz=z+4.;
            const OriginEpoch mid{9,std::round(.5*px/kBlock)*kBlock,std::round(.5*pz/kBlock)*kBlock,255};
            Extent player;player.Add(px,pz);
            Extent all=player;all.Add(-246.,-821.);all.Add(260.,260.);
            limits::Contacts layer;
            layer.AddActors(all);layer.AddTile({-2,-2},false);layer.AddTile({1,1},false);
            const Field f{player.Reach(mid.x,mid.z),42,62,false,0};
            OriginEpoch best=mid,pulse;
            const auto action=limits::Plan(player,layer.anchors,f,mid,24576.,best);
            CHECK(action!=Shift::kNoRoom && KeepsIn(layer.anchors,best.x,best.z,limits::kHalf));
            CHECK(limits::CanStand(best,limits::kHalf,px,pz));
            FlightBounds shots;
            const float p[3]={static_cast<float>(-best.x),12.f,static_cast<float>(-best.z)};
            const float v[3]={120.f,-3.f,156.f},a[3]={0.f,-9.8f,0.f};
            CHECK(shots.Add(best,limits::kHalf,p,v,a,4.f));
            const auto required=layer.Required(all,shots.completeSweep);
            CHECK(limits::Observe(best,required,shots,player,f,24576.,pulse));
            CHECK(std::abs(pulse.x-best.x)+std::abs(pulse.z-best.z)==kBlock);
            CHECK(KeepsIn(required,pulse.x,pulse.z,limits::kHalf));
            CHECK(limits::CanStand(pulse,limits::kHalf,px,pz));
            OriginEpoch afterPulse;
            CHECK(limits::Plan(player,required,f,pulse,24576.,afterPulse,player)==Shift::kStay);
            const Window landing{{pulse.x,0.,pulse.z},limits::kHalf,crew::bigworld::kStreamMargin};
            const auto target=BlockOf(px,pz);
            CHECK(InWindow(landing,{target.x-2,target.z-2}) && InWindow(landing,{target.x+2,target.z+2}));
        }
    CHECK(routes==2304);
}

void CoMovingBattle() {
    // Accumulated travel and simultaneous spread are not the same.
    // This tests the numeric scheduler only, with no stationary unit,
    // mission core or inactive player left in a distant theatre.
    for(int sign:{-1,1}) {
        OriginEpoch now;
        unsigned shifts=0;
        double worst=0.;
        for(int km=0;km<=40075;++km) {
            const double x=sign*km*1000.+.125;
            const double z=sign*(130-std::abs((km%260)-130))*100.+.375;
            Extent player;player.Add(x,z);
            Extent group=player;group.Add(x-6200.125,z-400.25);group.Add(x+1100.5,z+2100.5);
            const Field f{player.Reach(now.x,now.z),42,12,false,1};
            OriginEpoch next;
            const auto action=DecideBattle({player,true,false},f,group,now,{},kHalf,kShiftFrom,&next);
            CHECK(action!=Shift::kNoRoom);
            if(action==Shift::kMove) {
                const float local[3]={static_cast<float>(x-now.x),0.f,static_cast<float>(z-now.z)};
                const float v[3]={600.f,0.f,300.f},a[3]={0.f,-9.8f,0.f};
                FlightBounds shots;
                CHECK(shots.Add(now,kHalf,local,v,a,2.f) && ProtectFlight(group,player,{},shots,now,kHalf,next));
                CHECK(next.epoch==now.epoch+1 && ValidOrigin(next) && !next.battleBlocks);
                CHECK(KeepsIn(shots.completeSweep,next.x,next.z,kHalf));
                float offset[4];ShiftOffset(now,next,offset);
                CHECK(double(local[0]+offset[0])+next.x==x && double(local[2]+offset[2])+next.z==z);
                now=next;++shifts;
            }
            worst=(std::max)(worst,group.Reach(now.x,now.z));
            CHECK(KeepsIn(group,now.x,now.z,kHalf-2*kBlock));
        }
        CHECK(shifts>=800 && worst<kHalf-kContactMargin && std::abs(now.x)>40000000.);
    }
}

void JourneyRoster() {
    struct Identity {
        int serial=0;
        int Ctrl() const{return serial;}
        explicit operator bool() const{return serial!=0;}
    };
    journey::Roster<Identity> roster;
    int player=0,parked=0,other=0;
    auto take=[&](int token,bool listed,bool inside,bool valid) {
        journey::Snapshot s;
        s.players=1;s.complete=true;
        roster.Begin();
        roster.Record(s,&player,Identity{token},valid,inside);
        if(listed)roster.Record(s,&parked,Identity{72},false,true);
        else roster.Record(s,&other,Identity{72},false,true);
        s.original=roster.Size();
        return s;
    };
    CHECK(take(80,true,true,true).Valid());
    CHECK(take(80,true,true,true).Valid());
    CHECK(!take(81,true,true,true).Valid());      // address reuse
    CHECK(take(80,false,true,true).Gone()==1);   // replaced object at another address
    CHECK(!take(80,true,false,true).Valid());
    CHECK(!take(80,true,true,false).Valid());
    auto s=take(80,true,true,true);
    roster.Record(s,&player,{80},true,true);
    CHECK(!s.Valid());                          // duplicate list record
    s=take(80,true,true,true);s.others=1;
    CHECK(!s.Valid());
    roster.Clear();
    CHECK(roster.Size()==0 && take(81,true,true,true).Valid());

    limits::Contacts anchor;
    anchor.AddTile({-1,0},true);
    limits::Bodies physical;
    physical.worlds=2;physical.added=1;physical.moving=1;
    physical.bounds.Add(-130.,0.);
    const OriginEpoch goal{1,24576.,0.};
    FlightBounds shots;
    CHECK(journey::Measure(goal,kHalf,anchor,physical,shots).Valid());
    physical.worlds=1;
    CHECK(!journey::Measure(goal,kHalf,anchor,physical,shots).Valid());
    physical.worlds=2;physical.attached=1;
    CHECK(!journey::Measure(goal,kHalf,anchor,physical,shots).Valid());
    physical.attached=0;
    CHECK(!journey::Measure({1,24576.,0.,96},kHalf,anchor,physical,shots).Valid());
    shots.seen=1;
    CHECK(!journey::Measure(goal,kHalf,anchor,physical,shots).Valid());
    shots.completeSweep.Add(-55000.,0.);
    CHECK(!journey::Measure(goal,kHalf,anchor,physical,shots).Valid());
}

// Keep a compact traveller in the ordinary window in both directions,
// including negative world keys, crossing the date line's nominal
// distance. No actor or projectile is silently culled by the probe.
void LongJourneys() {
    for(double distance:{1000000.,2000000.,5000000.})for(int sign:{-1,1}) {
        OriginEpoch now{};
        unsigned outbound=0,inbound=0;
        for(int i=0;i<=static_cast<int>(distance/200.);++i) {
            const double along=(std::min)(i*400.,2.*distance-i*400.);
            const double x=-252.+sign*along,z=225.;
            Extent p;p.Add(x,z);
            const Field f{p.Reach(now.x,now.z),0,0,false,0};
            OriginEpoch next;
            const auto action=DecideBattle({p,true,false},f,p,now,{},kHalf,24576.,&next);
            CHECK(action!=Shift::kNoRoom);
            if(action==Shift::kMove) {
                limits::Contacts anchor;anchor.AddActors(p);
                limits::Bodies physical;
                physical.worlds=2;physical.added=1;physical.moving=1;
                physical.bounds=p;
                CHECK(journey::Measure(next,kHalf,anchor,physical,{}).Valid());
                CHECK(!next.battleBlocks && ValidOrigin(next) && next.epoch==now.epoch+1);
                if(i*400.<=distance)++outbound;else ++inbound;
                now=next;
            }
            CHECK(limits::CanStand(now,kHalf,x,z));
            CHECK(InWindow({{now.x,0.,now.z},kHalf,100.},BlockOf(x,z)));
        }
        CHECK(outbound>=39 && inbound>=39 && std::abs(now.x+252.)<24577.);
    }
}

void ConditionalFlight() {
    namespace bw=crew::bigworld;
    constexpr double half=bw::BattleHalf(255);
    for(int axis:{0,2})for(int sign:{-1,1}) {
        const OriginEpoch now{9,axis ? 0. : sign*256000.,axis ? sign*256000. : 0.,255};
        Extent live;
        live.Add(axis ? 0. : sign*510000.,axis ? sign*510000. : 0.);
        live.Add(axis ? -12. : -sign*830.,axis ? -sign*830. : 4.);
        OriginEpoch next;
        FlightBounds flight;
        CHECK(!RoundObservation(live,flight,now,half,next));
        const float p[]={static_cast<float>(-now.x),3.f,static_cast<float>(-now.z)};
        const float v[]={-500.f,10.f,700.f},a[]={0.f,-9.81f,0.f};
        CHECK(flight.Add(now,half,p,v,a,1.f));
        CHECK(RoundObservation(live,flight,now,half,next));
        CHECK(next.epoch==10 && next.battleBlocks==now.battleBlocks && ValidOrigin(next));
        CHECK((axis ? next.x : next.z)==0. && (axis ? next.z : next.x)==sign*(256000.-kShiftStep));
        CHECK(live.Reach(next.x,next.z)<=kMaxSafeReach && flight.sweep.Reach(next.x,next.z)<=half-bw::kStreamMargin);
        CHECK(!RoundObservation(live,flight,now,bw::kPlaceHalf,next));
        // There is no neighbouring origin when all four sides are
        // occupied. The diagnostic may not push any of them out.
        Extent fixed=live;
        fixed.Add(now.x-kMaxSafeReach,now.z-kMaxSafeReach);
        fixed.Add(now.x+kMaxSafeReach,now.z+kMaxSafeReach);
        CHECK(!RoundObservation(fixed,flight,now,half,next));
        flight.sweep.Add(now.x-261120.,now.z-261120.);
        flight.sweep.Add(now.x+261120.,now.z+261120.);
        CHECK(!RoundObservation(live,flight,now,half,next));
    }
}

void ObservationHeadings() {
    namespace bw=crew::bigworld;
    constexpr double half=bw::BattleHalf(255);
    unsigned routes=0;
    for(double metres:{320000.,480000.,500000.,510000.,600000.,700000.,720000.}) {
        for(int angle=0;angle<360;++angle) {
            const double rad=angle*3.14159265358979323846/180.;
            const double x=metres*std::cos(rad),z=metres*std::sin(rad);
            if((std::max)(std::abs(x),std::abs(z))>510000.0001)continue;
            ++routes;
            Extent player;player.Add(x-12.,z+4.);
            Extent actors=player;actors.Add(-830.,-1020.);actors.Add(1040.,880.);
            OriginEpoch at{},next{};
            CHECK(DecideBattle({player,true,false},{player.Reach(0.,0.),42,1,false,0},actors,
                               {8,0.,0.,255},{},half,kShiftFrom,&at)==Shift::kMove);
            const float p[]={static_cast<float>(-at.x),10.f,static_cast<float>(-at.z)};
            const float v[]={1600.f,50.f,1200.f},a[]={2.f,-10.f,0.f};
            FlightBounds flight;flight.Cadence(.10);
            CHECK(flight.Add(at,half,p,v,a,250.f));
            CHECK(RoundObservation(actors,flight,at,half,next));
            CHECK(std::abs(next.x-at.x)+std::abs(next.z-at.z)==kShiftStep);
            CHECK(actors.Reach(next.x,next.z)<=kMaxSafeReach && flight.sweep.Reach(next.x,next.z)<=half-bw::kStreamMargin);
        }
    }
    CHECK(routes==1564);
}

void IncomingFlights() {
    namespace bw=crew::bigworld;
    constexpr double half=bw::kPlaceHalf,edge=half-bw::kStreamMargin;
    const OriginEpoch now{3,-3072.,8192.};
    for(int sign:{-1,1})for(int axis:{0,2}) {
        FlightBounds back,depart,miss,bend;
        float p[3]{},v[3]{},a[3]{};
        p[axis]=sign*61600.f;v[axis]=-sign*12000.f;
        CHECK(back.Add(now,half,p,v,a,.5f) && back.inside==1);
        const int dimension=axis/2;
        const double centre=axis ? now.z : now.x;
        CHECK(back.sweep.Side(dimension,centre)==edge);
        CHECK(std::abs((sign>0 ? back.sweep.lo[dimension] : back.sweep.hi[dimension])-centre)==61199.5);
        v[axis]=-v[axis];
        CHECK(depart.Add(now,half,p,v,a,.5f) && !depart.sweep.any);
        v[axis]=0.f;a[axis]=-sign*500000.f;
        CHECK(bend.Add(now,half,p,v,a,.5f) && bend.inside==1);
        p[axis]=-sign*61700.f;v[axis]=sign*12000.f;a[axis]=0.f;
        p[2-axis]=61400.f;v[2-axis]=40000.f;
        CHECK(miss.Add(now,half,p,v,a,.5f) && !miss.sweep.any);
    }
    // Compare against actual parabolic positions on either side of
    // corners, with the origin already displaced in both dimensions.
    std::minstd_rand random(42);
    std::uniform_real_distribution<float> around(-1600.f,1600.f),speed(-20000.f,20000.f);
    unsigned covered=0;
    for(int i=0;i<1024;++i) {
        FlightBounds flight;
        flight.Cadence(i%3==0 ? .005 : i%3==1 ? .05 : .15);
        const float p[3]={(i&1 ? 1.f : -1.f)*bw::kPlaceHalf+around(random),0.f,
                          (i&2 ? 1.f : -1.f)*bw::kPlaceHalf+around(random)};
        const float v[3]={speed(random),0.f,speed(random)},a[3]={speed(random),0.f,speed(random)};
        CHECK(flight.Add(now,half,p,v,a,60.f));
        for(int j=0;j<=32;++j) {
            const double t=flight.seconds*j/32.;
            const auto coord=[&](int k){return double(p[k])+t*(v[k]+.5*t*a[k]);};
            const auto x=coord(0),z=coord(2);
            if(std::abs(x)>half || std::abs(z)>half)continue;
            const auto wx=now.x+std::clamp(x,-edge,edge),wz=now.z+std::clamp(z,-edge,edge);
            CHECK(flight.sweep.any && flight.sweep.lo[0]<=wx && flight.sweep.hi[0]>=wx &&
                  flight.sweep.lo[1]<=wz && flight.sweep.hi[1]>=wz);
            ++covered;
        }
    }
    CHECK(covered>6000);
}

void Plans() {
    Extent p,all;OriginEpoch now,next;
    CHECK(PlanShift(p,all,now,kHalf,kShiftFrom,&next)==Shift::kStay);
    p.Add(100,200);all=p;
    CHECK(PlanShift(p,all,now,kHalf,kShiftFrom,&next)==Shift::kStay);
    Extent f;f.Add(40000,200);all=f;
    CHECK(PlanShift(f,all,now,kHalf,kShiftFrom,&next)==Shift::kMove && next.epoch==1 && next.x==39936.0 && next.z==0.0 && ValidOrigin(next));
    // a vehicle parked at the start is not left outside
    all.Add(-500,0);
    CHECK(PlanShift(f,all,now,kHalf,kShiftFrom,&next)==Shift::kMove && all.Reach(next.x,next.z)<=kHalf-kShiftRoom);
    all.Add(-60000,0);
    CHECK(PlanShift(f,all,now,kHalf,kShiftFrom,&next)==Shift::kMove && next.x<=2048.0+1024.0+500.0 ? all.Reach(next.x,next.z)<=kHalf-kShiftRoom : true);
    Extent wide=f;wide.Add(-90000,0);
    CHECK(PlanShift(f,wide,now,kHalf,kShiftFrom,&next)==Shift::kNoRoom);
    // two players far apart either side: no origin brings them nearer (nothing would be outside the box)
    Extent two;two.Add(40000,0);two.Add(-40000,0);
    CHECK(PlanShift(two,two,now,kHalf,kShiftFrom,&next)==Shift::kStay);
    // the live straight flight (2026-12-22, begin 8192): 4608 m off along z, left alone, keeps the gain too small until 8704:
    // not yet, and nothing is in the way
    Extent fly;fly.Add(8198,4608);
    Extent left=fly;left.Add(-4608,4629);
    CHECK(PlanShift(fly,left,now,kHalf,8192.0,&next)==Shift::kStay);
    Extent on;on.Add(8710.8,4608);left.Add(8710.8,4608);
    CHECK(PlanShift(on,left,now,kHalf,8192.0,&next)==Shift::kMove && next.x==9216.0 && next.z==0.0);
    // something at the other end of the box holds the origin where it gains nothing: that is no room
    Extent held=f;held.Add(-63000,0);
    CHECK(PlanShift(f,held,now,kHalf,kShiftFrom,&next)==Shift::kNoRoom);
    // both axes
    Extent d;d.Add(-50000.5,45000.25);
    CHECK(PlanShift(d,d,now,kHalf,kShiftFrom,&next)==Shift::kMove && d.Reach(next.x,next.z)<=512.0);
    CHECK(!ValidOrigin({1,5.0,0}) && !ValidOrigin({0,1024.0,0}) && ValidOrigin({}) && !ValidOrigin({1,INFINITY,0}));
    // when it may: near the threshold only with the field quiet, further out with whatever is alive, never under a call
    using F=crew::streamworld::Field;
    CHECK(!ShiftWanted(F{32768,0,0,false},kShiftFrom) && ShiftWanted(F{32769,0,0,false},kShiftFrom));
    CHECK(!ShiftWanted(F{40000,3,0,false},kShiftFrom) && !ShiftWanted(F{40000,0,1,false},kShiftFrom) && !ShiftWanted(F{60000,0,0,true},kShiftFrom));
    CHECK(ShiftWanted(F{49153,3,9,false},kShiftFrom) && kShiftFrom*kShiftUrgent<kHalf-kShiftRoom);
    CHECK(!ShiftWanted(F{NAN,0,0,false},kShiftFrom));
}

void MissionAnchors() {
    Extent core;
    core.Add(-5112,-6144);core.Add(5112,5112);
    double sx=0,sz=0;
    MissionSpawnOffset(core,sx,sz);
    Extent spawn;spawn.Add(sx,sz);
    CHECK(!MissionNear(spawn,core,0,0,kMissionNear));
    CHECK(spawn.Reach(0,0)<kShiftFrom);
    // A player can fly in any cardinal direction, turn around and return.
    // Every epoch chosen by the host keeps other members inside the box.
    for(int axis=0;axis<2;++axis)for(int sign:{-1,1}) {
        OriginEpoch now{};
        unsigned shifts=0;
        for(int k=0;k<=1000;++k) {
            const double travel=(k<=500 ? k : 1000-k)*1000.*sign;
            Extent players;
            players.Add(axis ? 150.5 : travel,axis ? travel : -750.25);
            players.Add(axis ? -450.5 : travel+750,axis ? travel-750 : 500.75);
            Extent all=players;all.Add(axis ? 0 : travel-2000,axis ? travel-2000 : 0);
            const Field f{players.Reach(now.x,now.z),1,2,false,1};
            OriginEpoch next;
            const auto s=DecideMission({players,true,false},f,all,now,core,kHalf,kShiftFrom,&next);
            CHECK(s!=Shift::kNoRoom);
            if(s==Shift::kMove) {
                CHECK(ValidOrigin(next) && next.epoch==now.epoch+1);
                CHECK(KeepsIn(all,next.x,next.z,kHalf));
                ++shifts;now=next;
                const Field again{players.Reach(now.x,now.z),1,2,false,1};
                CHECK(!MissionShiftWanted(players,again,now,core,kShiftFrom));
            }
            if(now.x!=0. || now.z!=0.)CHECK(!MissionNear(players,core,now.x,now.z,kMissionNear));
            if(std::fabs(travel)<10000)CHECK(now.x==0 && now.z==0);
        }
        CHECK(shifts>=15 && shifts<=90);
        CHECK(now.x==0 && now.z==0);
    }
    Extent p;p.Add(25,350);
    OriginEpoch shifted{12,44032,0},out;
    Field returning{p.Reach(shifted.x,shifted.z),4,1,false,1};
    CHECK(DecideMission({p,true,false},returning,p,shifted,core,kHalf,kShiftFrom,&out)==Shift::kMove &&
          out.x==0 && out.z==0 && out.epoch==13);
    returning.calls=true;
    CHECK(DecideMission({p,true,false},returning,p,shifted,core,kHalf,kShiftFrom,&out)==Shift::kStay);
    returning.calls=false;
    CHECK(DecideMission({p,true,true},returning,p,shifted,core,kHalf,kShiftFrom,&out)==Shift::kStay);
    CHECK(DecideMission({p,false,false},returning,p,shifted,core,kHalf,kShiftFrom,&out)==Shift::kStay);
    Extent both=p;both.Add(180000,0);
    CHECK(DecideMission({p,true,false},returning,both,shifted,core,kHalf,kShiftFrom,&out)==Shift::kNoRoom);
    // A split party: retain original city meshes for the member on foot.
    Extent split=p;split.Add(54800,800);
    const Field flying{split.Reach(0,0)};
    CHECK(ShiftWanted(flying,kShiftFrom) && !MissionShiftWanted(split,flying,{},core,kShiftFrom));
    CHECK(DecideMission({split,true,false},{split.Reach(shifted.x,shifted.z)},split,shifted,core,kHalf,kShiftFrom,&out)
          ==Shift::kMove && out.x==0 && out.z==0);
    split.Add(58700,800);
    CHECK(!MissionShiftWanted(split,{split.Reach(0,0)},{},core,kShiftFrom));
    split.Add(62300,800);
    CHECK(MissionShiftWanted(split,{split.Reach(0,0)},{},core,kShiftFrom));
    CHECK(DecideMission({split,true,false},{split.Reach(0,0)},split,{},core,kHalf,kShiftFrom,&out)==Shift::kMove &&
          KeepsIn(split,out.x,out.z,kHalf) && !MissionNear(split,core,out.x,out.z,kMissionNear));
    // The shape leaves the active window, stays out on a diagonal leg,
    // comes back, and returns to the exact original double position.
    const float lo[]={-65636,-32768,-65636},hi[]={65636,32768,65636};
    const double start[]={-525.1122334455,4.4,733.333333333333};
    double at[]={start[0],start[1],start[2]};
    int shape=0,replacement=0;
    anchor::Fixed prev{};
    OriginEpoch old{};
    for(const auto& next:{OriginEpoch{1,45056,0},OriginEpoch{2,82944,40960},
                           OriginEpoch{3,132096,81920},OriginEpoch{4,46080,15360},OriginEpoch{5,0,0}}) {
        float by[4];ShiftOffset(old,next,by);
        anchor::Fixed cur;
        const bool replace=anchor::Project(cur,&prev,0x1000021,&shape,at,old,by,lo,hi);
        if(next.epoch==2 || next.epoch==3) {
            CHECK(cur.parked && replace);
            CHECK(cur.local[1]<-2048 && cur.local[0]>=lo[0]+kShiftRoom && cur.local[2]>=lo[2]+kShiftRoom);
        } else {
            CHECK(!cur.parked && cur.local[0]==start[0]-next.x && cur.local[2]==start[2]-next.z);
            if(next.epoch==4)CHECK(replace);
        }
        for(int i=0;i<3;++i)at[i]=cur.local[i];
        CHECK(anchor::Current(cur,0x1000021,&shape,at));
        CHECK(!anchor::Current(cur,0x2000021,&shape,at));
        CHECK(!anchor::Current(cur,0x1000021,&replacement,at));
        at[0]+=1;CHECK(!anchor::Current(cur,0x1000021,&shape,at));at[0]=cur.local[0];
        prev=cur;old=next;
    }
    CHECK(at[0]==start[0] && at[1]==start[1] && at[2]==start[2]);
    // A rotated FMEX leaf, including a box enlarged after the first shift.
    const float matrix[]={0,0,1,0, 0,1,0,0, -1,0,0,0, 51.123f,4.5f,-63.882f,1};
    float model[]={15,2,25,0, 17,5,32,0};
    const float w[]={1,1,1,1};
    float obb[16]{},world[16]{},dest[16]{},calc[16]{};
    unsigned char identity=0;
    anchor::Draw draw;
    std::memcpy(world,matrix,sizeof world);
    for(double x:{40960.,122880.,49152.,0.}) {
        CHECK(ObbOf(model,model+4,world,w,obb));
        CHECK(anchor::ProjectDraw(draw,&identity,model,world,obb,w,x,0,lo,hi,dest,calc));
        if(x>kHalf)CHECK(dest[13]<-2048.f);
        else CHECK(dest[12]==static_cast<float>(matrix[12]-x));
        CHECK(std::memcmp(matrix,dest,12*sizeof(float))==0);
        CHECK(ObbOf(model,model+4,dest,w,obb) && std::memcmp(obb,calc,sizeof obb)==0);
        std::memcpy(world,dest,sizeof dest);
        model[1]-=2.f;model[5]+=2.f;
    }
    CHECK(std::memcmp(matrix,world,sizeof world)==0);
    CHECK(ObbOf(model,model+4,world,w,obb));
    obb[0]+=1;
    CHECK(!anchor::ProjectDraw(draw,&identity,model,world,obb,w,0,0,lo,hi,dest,calc));
}

void NavigationEdits() {
    namespace nav=crew::navchanges;
    nav::Reset();
    const auto initial=nav::Latest(),graph=nav::Graph();
    const float zero[3]{},away[]={-32768,0,16384},back[]={32768,0,-16384};
    nav::MoveOrigin(zero);
    CHECK(nav::Graph()==graph && nav::Latest()==initial && !nav::Any());
    nav::MoveOrigin(away);
    const auto shifted=nav::Latest();
    CHECK(shifted>initial && nav::Graph()>graph && nav::Any());
    CHECK(nav::Version(1,1,1,1)==shifted && nav::Affected(1,1,1,1,0));
    nav::MoveOrigin(back);
    CHECK(!nav::Any() && !nav::Affected(1,1,1,1,0) && nav::Version(1,1,1,1)>shifted);

    nav::Changed(-65,-1,-64,0);  // across a negative tile and cell boundary
    CHECK(nav::Affected(-65,-1,-65,-1,0) && !nav::Affected(4,4,4,4,0));
    nav::MoveOrigin(away);
    const auto frame=nav::Latest();
    nav::Changed(-.5f,63.f,.5f,64.f);
    CHECK(nav::Version(.25f,64.f,.25f,64.f)>frame);
    CHECK(nav::Version(4.f,64.f,4.f,64.f)==frame);
    nav::MoveOrigin(back);
    CHECK(nav::Affected(-65,-1,-65,-1,0) && nav::Affected(-64,0,-64,0,0));
    CHECK(nav::Affected(32767.5f,-16321,32767.5f,-16321,0));
    CHECK(nav::Affected(32768.5f,-16320,32768.5f,-16320,0));
    CHECK(!nav::Affected(0,64,0,64,0) && !nav::Affected(4,4,4,4,0));
    CHECK(nav::Version(4,4,4,4)==nav::Latest());
    // No float accumulation at a far origin. The two cells on either
    // side of zero survive a trip without folding into one world key.
    const float farOut[]={-536870912.f,0,536870912.f},farBack[]={536870912.f,0,-536870912.f};
    nav::MoveOrigin(farOut);
    const auto farFrame=nav::Latest();
    nav::Changed(-.25f,-.25f,-.25f,-.25f);
    CHECK(nav::Version(-.25f,-.25f,-.25f,-.25f)>farFrame &&
          nav::Version(.25f,.25f,.25f,.25f)==farFrame);
    nav::MoveOrigin(farBack);
    CHECK(!nav::Affected(.25f,.25f,.25f,.25f,0));
    const float invalid[]={.125f,0,0};
    nav::MoveOrigin(invalid);
    CHECK(nav::Affected(100,100,100,100,0));
    nav::Reset();
    CHECK(!nav::Any() && !nav::Affected(-65,-1,-65,-1,0));
}

// The game's ticks round a shift that leaves the player outside the new box (2026-12-22, the live run's epochs 9 to 97): it is put
// at the new origin, its own place is written by the next step, and the host decides in between. One shift, then quiet.
void PutBack() {
    OriginEpoch at{8,50176,-9216},asked{9,-27648,-27648};
    double shown[2]={50306.6,999.5},real[2]={shown[0],shown[1]};     // world: what the object says, where the character is
    int shifts=0;
    bool due=true;
    for(int tick=0;tick<200;++tick) {
        shown[0]=real[0];shown[1]=real[1];                           // the step before wrote it
        bool put=false;
        if(due) {
            due=false;at=asked;++shifts;
            Extent me;me.Add(real[0],real[1]);
            if(!KeepsIn(me,at.x,at.z,kHalf)){real[0]=at.x;real[1]=at.z;put=true;}
        }
        Reading r;r.players.Add(shown[0],shown[1]);r.complete=true;r.put=put;
        Extent all;
        if(r.players.Reach(at.x,at.z)<=kHalf)all=r.players;
        const crew::streamworld::Field f{r.players.Reach(at.x,at.z),0,0,false};
        if(Decide(r,f,all,at,kHalf,kShiftFrom,&asked)==Shift::kMove)due=true;
    }
    CHECK(shifts==1 && at==(OriginEpoch{9,-27648,-27648}) && shown[0]==-27648.0);
    // it is only that one reading that is passed over
    Reading r;r.players.Add(40000,0);r.complete=true;
    OriginEpoch next;
    const crew::streamworld::Field f{40000,0,0,false};
    CHECK(Decide(r,f,r.players,{},kHalf,kShiftFrom,&next)==Shift::kMove && next.x==39936.0);
    r.put=true;
    CHECK(Decide(r,f,r.players,{},kHalf,kShiftFrom,&next)==Shift::kStay);
    r.put=false;r.complete=false;
    CHECK(Decide(r,f,r.players,{},kHalf,kShiftFrom,&next)==Shift::kStay);
    // a blast still on its way is not a quiet field; it does not hold the edge of the box either
    Field w{40000,0,0,false,1};
    CHECK(!ShiftWanted(w,kShiftFrom));
    w.waves=0;CHECK(ShiftWanted(w,kShiftFrom));
    w.waves=1;w.reach=kShiftFrom*kShiftUrgent+1;CHECK(ShiftWanted(w,kShiftFrom));
    // what the probe may ask for: the live run's two moves from its own start keep the player in, the one it asked for did not
    Extent me;me.Add(50306.6,999.5);
    CHECK(KeepsIn(me,49152.0-9216,-9216,kHalf) && KeepsIn(me,49152.0-27648,-27648,kHalf) && !KeepsIn(me,-27648,-27648,kHalf));
}

// The game's side of one flight: a flyer stepping in float, blocks laid by key, a tank parked where the flight began.
void Flight(double begin,double length,unsigned* shifts) {
    Edits edits;
    std::vector<Event> digs;
    for(std::uint32_t i=1;i<=200;++i){Event e;e.seq=i;e.x=i*2500.0+13.25;e.z=-71.5;e.radius=20;e.depth=6;edits.Apply(e);digs.push_back(e);}
    OriginEpoch at;
    const float step=20.0f;                       // m a frame (1200 m/s): whole, so the sum has no rounding of its own
    float flyer[2]={0.25f,-3.5f};
    double truth=0.25,worst=0,ground=0;
    unsigned seen=0;
    for(int frame=0;truth<length;++frame) {
        flyer[0]+=step;truth+=step;
        worst=std::max(worst,std::max(std::fabs(flyer[0]+at.x-truth),std::fabs(flyer[1]+at.z+3.5)));
        Extent p;p.Add(flyer[0]+at.x,flyer[1]+at.z);
        OriginEpoch next;
        if(PlanShift(p,p,at,kHalf,begin,&next)==Shift::kMove) {
            float off[4];ShiftOffset(at,next,off);
            CHECK(std::fmod(off[0],1024.0f)==0.0f && off[1]==0.0f && next.epoch==at.epoch+1);
            // a block's corners: laid again from its key, exact in the new origin
            const BlockKey k=BlockOf(truth,flyer[1]+at.z);
            const double cx=k.x*kBlock;
            CHECK(static_cast<double>(static_cast<float>(cx-next.x))+next.x==cx);
            flyer[0]+=off[0];flyer[1]+=off[2];at=next;++seen;
            CHECK(std::fabs(flyer[0])<=1024.0f);
        }
        CHECK(std::fabs(flyer[0])<=begin+step && p.Reach(at.x,at.z)<kHalf-kShiftRoom);
        // the ground under it, read at the local place put back into the world
        if(frame%7==0)ground=std::max(ground,std::fabs(SurfaceY(edits,0,flyer[0]+at.x,flyer[1]+at.z)-SurfaceY(edits,0,truth,-3.5)));
    }
    CHECK(worst==0.0);
    CHECK(ground==0.0);
    std::printf("flight %.0f km, origin moved every %.0f m: %u shifts, world error %g m, ground error %g m\n",length/1000,begin,seen,worst,ground);
    *shifts=seen;
}

void Shells() {
    // the same shell from three origins: the same call, the same place
    Window a;a.half=kHalf;
    Window b=a;b.origin.x=65536;
    Window c=a;c.origin.z=-131072;
    const double p[3]={60000,900,0},v[3]={30,0,0};
    Impact im;im.hit=true;im.x=66500;im.z=0;im.t=3.0;
    CHECK(FarShellCall(a,p,v,im,1.0/60)!=FarCall::kLeave);
    CHECK(FarShellCall(b,p,v,im,1.0/60)==FarCall::kLeave);
    // another member has not taken the shift yet: its ground is there, so the shell is the game's
    CHECK(FarShellCall(a,p,v,im,1.0/60,&b,1)==FarCall::kLeave && FarShellCall(a,p,v,im,1.0/60,&c,1)!=FarCall::kLeave);
    const Window both[2]={c,b};
    CHECK(FarShellCall(a,p,v,im,1.0/60,both,2)==FarCall::kLeave);
    Impact none;
    CHECK(FarShellCall(c,p,v,none,1.0/60,&b,1)==FarCall::kLeave);
    // every member's window decides alike wherever its own origin is
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> at(-150000,150000);
    for(int i=0;i<2000;++i) {
        Impact r;r.hit=true;r.x=at(rng);r.z=at(rng);r.t=5;
        const bool in=LandsInside(a,r.x,r.z) || LandsInside(b,r.x,r.z);
        CHECK((FarShellCall(a,p,v,r,1.0/60,&b,1)==FarCall::kLeave)==in && (FarShellCall(b,p,v,r,1.0/60,&a,1)==FarCall::kLeave)==in);
    }
}

struct Wire { std::uint32_t from,to;net::Bytes bytes; };
std::deque<Wire> wires;
class Machine final : public net::Env {
public:
    Machine(std::uint32_t id,bool host) : id_(id),host_(host),room(*this) {}
    std::uint32_t id_;bool host_;std::vector<std::uint32_t> peers;
    std::uint64_t data=0xABCDEF;
    Edits game;OriginEpoch origin;int moved=0;
    float body[2]={300.5f,-20.25f};              // something of the game's, local
    net::Room room;
    bool Host() const override { return host_; }
    std::uint32_t HostPeer() const override { return host_ ? 0u : 1u; }
    bool Online() const override { return true; }
    std::uint64_t Data() const override { return data; }
    bool Send(std::uint32_t p,const net::Bytes& b) override { wires.push_back({id_,p,b});return true; }
    void Broadcast(const net::Bytes& b) override { for(auto p:peers)wires.push_back({id_,p,b}); }
    bool SendHost(const net::Bytes& b) override { wires.push_back({id_,1,b});return true; }
    void Apply(const Event& e) override { game.Apply(e); }
    void Replace(const Edits& t) override { game=t; }
    void Origin(const OriginEpoch& o) override {
        float off[4];ShiftOffset(origin,o,off);
        body[0]+=off[0];body[1]+=off[2];origin=o;++moved;
    }
};
std::vector<Machine*> all;
void Deliver() {
    while(!wires.empty()) {
        const Wire w=wires.front();wires.pop_front();
        for(auto* m:all)if(m->id_==w.to)m->room.Receive(w.from,w.bytes.data(),w.bytes.size());
    }
}

void Rooms() {
    Machine host(1,true),g(2,false),late(3,false);
    host.peers={2};all={&host,&g,&late};
    host.room.Start(77);g.room.Start(0);Deliver();host.room.HashRound();Deliver();
    CHECK(g.room.Key()==host.room.Key() && g.room.Where()==OriginEpoch{});
    host.room.Dig(0,48000.5,10,15,4);Deliver();
    const double bodyWorld=300.5;
    OriginEpoch o{1,40960,0};
    CHECK(!g.room.Shift(o));                            // the host's alone
    CHECK(!host.room.Shift({2,40960,0}) && !host.room.Shift({1,40961,0}));
    CHECK(host.room.Shift(o) && host.origin==o && !(g.origin==o));
    Deliver();
    CHECK(g.origin==o && g.moved==1 && g.game.Hash()==host.game.Hash());
    CHECK(host.body[0]+host.origin.x==bodyWorld && g.body[0]+g.origin.x==bodyWorld);
    // heard twice: nothing
    const net::Bytes again=net::EncodeShift(host.room.Key(),o);
    g.room.Receive(1,again.data(),again.size());
    CHECK(g.moved==1 && g.room.Counts().stale>=1);
    // from a peer that is not the host, or cut, or off the blocks: nothing
    const net::Bytes two=net::EncodeShift(host.room.Key(),OriginEpoch{2,81920,0});
    g.room.Receive(3,two.data(),two.size());
    CHECK(g.moved==1);
    net::Message m;
    CHECK(net::Decode(two.data(),two.size(),m) && m.kind==net::Kind::shift && m.origin==(OriginEpoch{2,81920,0}));
    net::Bytes cut=two;cut.pop_back();
    CHECK(!net::Decode(cut.data(),cut.size(),m));
    const net::Bytes off=net::EncodeShift(host.room.Key(),OriginEpoch{2,81921,0});
    CHECK(!net::Decode(off.data(),off.size(),m));
    // the ground is the same ground from either origin, at the dig
    CHECK(SurfaceY(host.game,0,48000.5,10)==SurfaceY(g.game,0,(48000.5-g.origin.x)+g.origin.x,10) && SurfaceY(host.game,0,48000.5,10)!=SurfaceY(Edits{},0,48000.5,10));
    // two more, then a guest that comes late: the current one at once, with the table
    CHECK(host.room.Shift({2,81920,-1024}) && host.room.Shift({3,122880,-1024}));Deliver();
    host.peers={2,3};late.room.Start(0);host.room.Joined(3);Deliver();
    CHECK(late.origin==(OriginEpoch{3,122880,-1024}) && late.origin==host.origin && g.origin==host.origin && late.game.Hash()==host.game.Hash());
    CHECK(late.body[0]+late.origin.x==bodyWorld || std::fabs(late.body[0]+late.origin.x-bodyWorld)<=0.008);
    // Growth is host ordered and monotone for the entire mission.
    CHECK(host.room.Shift({4,122880,-1024,96}));Deliver();
    CHECK(g.origin.battleBlocks==96 && late.origin==host.origin);
    CHECK(!host.room.Shift({5,122880,-1024,65}));
    const auto shrink=net::EncodeShift(host.room.Key(),{5,122880,-1024,65});
    g.room.Receive(1,shrink.data(),shrink.size());
    CHECK(g.origin==host.origin);
    const auto bad=net::EncodeShift(host.room.Key(),{5,122880,-1024,256});
    CHECK(!net::Decode(bad.data(),bad.size(),m));
    host.peers={2};
    CHECK(host.room.Shift({5,124928,0,127}));Deliver();
    CHECK(g.origin==host.origin && late.origin.battleBlocks==96);
    host.peers={2,3};host.room.Joined(3);Deliver();
    CHECK(late.origin==host.origin && late.origin.battleBlocks==127);
    host.peers={2};
    CHECK(host.room.Shift({6,196608,0,223}) && host.room.Shift({7,254976,0,255}));Deliver();
    CHECK(g.origin==host.origin && late.origin.battleBlocks==127);
    host.peers={2,3};host.room.Joined(3);Deliver();
    CHECK(late.origin==host.origin && late.origin.battleBlocks==255);
    CHECK(!host.room.Shift({8,254976,0,127}) && !host.room.Shift({8,254976,0,256}));
    // the next mission: every machine back at its own origin
    host.room.Start(78);g.room.Start(0);late.room.Start(0);Deliver();host.room.HashRound();Deliver();
    CHECK(host.room.Where()==OriginEpoch{} && g.room.Where()==OriginEpoch{} && late.room.Where()==OriginEpoch{});
    // the last run's, on its way still: nothing
    const int before=g.moved;
    const net::Bytes old=net::EncodeShift(net::RunKey{host.data,77},OriginEpoch{9,1024,0});
    g.room.Receive(1,old.data(),old.size());
    CHECK(g.moved==before && g.room.Where()==OriginEpoch{});
}

constexpr std::uint32_t kLocal=0x11111111u,kWorld=0x22222222u;
std::vector<int> got;
bool Take(std::uint32_t,const char*,const void* b,std::size_t n,std::uint64_t) noexcept { got.push_back(static_cast<int>(crew::wire::HeadWord(b,n,2)));return true; }
pn::Room RoomOf() {
    static std::uint64_t sessions[3]={0,5,6};
    pn::Room r;r.context.ready=true;r.context.epoch=1;r.context.peerCount=2;r.context.localPuid="me";
    r.context.send=+[](std::uint32_t,const void*,std::size_t) noexcept { return true; };
    r.peerSessions=sessions;r.peersReady=true;
    return r;
}
void Gate() {
    pn::Stack a,b;
    for(pn::Stack* s:{&a,&b}) {
        pn::Channel l;l.name="l";l.magic=kLocal;l.version=1;l.local=true;l.receive=&Take;
        pn::Channel w=l;w.name="w";w.magic=kWorld;w.local=false;
        CHECK(s->Register(l) && s->Register(w));
        s->Update(RoomOf(),0);
    }
    const auto send=[&](std::uint32_t magic,int n) {
        std::vector<unsigned char> m(12);
        crew::wire::Writer x(m.data(),m.size());x.U32(magic).U32(1).U32(static_cast<std::uint32_t>(n));
        unsigned char out[pn::kMaxPayload];bool fits=true;
        const std::size_t f=a.Frame(m.data(),m.size(),out,&fits);
        CHECK(fits);
        if(f)m.assign(out,out+f);
        return m;
    };
    const auto recv=[&](const std::vector<unsigned char>& m,bool state=false){return b.Receive(1,"p",m.data(),m.size(),0,state);};
    const auto m1=send(kLocal,1);
    CHECK(m1.size()==12 && recv(m1) && got.size()==1);
    a.SetOrigin({77,0,0,0});b.SetOrigin({77,0,0,0});
    CHECK(send(kLocal,1).size()==12);                       // no shift yet: nothing on the wire
    // the sender moved first: kept, then given in order once this machine moved
    a.SetOrigin({77,1,40,0});
    CHECK(send(kWorld,2).size()==12);
    const auto m3=send(kLocal,3),m4=send(kLocal,4);
    CHECK(m3.size()==12+pn::kOriginHead && recv(m3) && recv(m4) && got.size()==1 && b.HeldForOrigin()==2);
    CHECK(recv(send(kWorld,5)) && got.size()==2);           // no positions: not held
    CHECK(recv(m3,true) && b.HeldForOrigin()==2 && b.StaleOrigin()==1);   // a state message is never kept: the next replaces it
    b.Update(RoomOf(),0);CHECK(got.size()==2);
    b.SetOrigin({77,1,40,0});b.Update(RoomOf(),0);
    CHECK(got.size()==4 && got[2]==3 && got[3]==4 && !b.HeldForOrigin());
    CHECK(recv(m4) && got.size()==5);
    // an older origin's, one with none: dropped
    b.SetOrigin({77,2,80,0});
    CHECK(recv(m4) && recv(m1) && got.size()==5 && b.StaleOrigin()==3);
    // another run's
    a.SetOrigin({78,5,9,9});
    CHECK(recv(send(kLocal,6)) && got.size()==5 && !b.HeldForOrigin());
    // a reset forgets what was kept
    a.SetOrigin({77,3,120,0});recv(send(kLocal,7));CHECK(b.HeldForOrigin()==1);
    b.Reset();CHECK(!b.HeldForOrigin());
    // a framed message is never larger than the transport takes
    std::vector<unsigned char> big(pn::kMaxPayload,0);crew::wire::Writer(big.data(),8).U32(kLocal).U32(1);
    unsigned char out[pn::kMaxPayload];bool fits=true;
    CHECK(!a.Frame(big.data(),big.size(),out,&fits) && !fits);
    // a broken head: the stack's, dropped
    auto broken=send(kLocal,8);broken.resize(pn::kOriginHead);
    CHECK(recv(broken) && got.size()==5);
    // the support protocol's: moved, never dropped
    crew::support_net::Message q;q.kind=crew::support_net::Kind::request;q.target[0]=100;q.target[2]=-7;
    crew::support_net::MovePositions(q,-40960.0f,1024.0f);
    CHECK(q.target[0]==-40860.0f && q.target[2]==1017.0f);
    crew::support_net::Plan p;p.count=2;p.units[0].resourceId=9;p.units[1].resourceId=crew::support_net::kExistingVehicle;
    crew::support_net::MovePositions(p,1024.0f,0.0f);
    CHECK(p.target[0]==1024.0f && p.units[0].matrix[12]==1024.0f && p.units[1].matrix[12]==0.0f);
}
}  // namespace

int main() {
    NativeBattle();
    SplitBattle();
    FlightCoverage();
    IncomingFlights();
    ConditionalFlight();
    LastTierCoverage();
    LastTierHeadings();
    CoMovingBattle();
    LongJourneys();
    JourneyRoster();
    SweepEndpoints();
    ObservationHeadings();
    MotionObservations();
    Plans();
    MissionAnchors();
    NavigationEdits();
    PutBack();
    unsigned a=0,b=0;
    Flight(kShiftFrom,500000,&a);
    Flight(8192.0,60000,&b);
    CHECK(a>=14 && b>=6);
    Shells();
    Rooms();
    Gate();
    std::printf("streamworld_origin: %d checks, %d failures\n",checks,failures);
    return failures ? 1 : 0;
}
