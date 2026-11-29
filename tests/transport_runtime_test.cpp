// Execute src/transport.cpp itself against stand-ins: vehicles and squads are memory blocks a small world model moves
// in answer to the calls transport.cpp makes (a route post drives the truck, a ferry flies the helicopter, boarding seats
// a squad near its vehicle). Checks a whole ground trip, an empty vehicle, a near order, a helicopter assault with two
// squads (by hovering: down ropes, jets and a hard landing by class; a hover never held: it lands them), WITHDRAW, a
// leader's succession and the paratroop drop. No game is loaded.
#include "../src/transport.cpp"
#include <cstdio>
#include <cstdlib>

namespace crew {
unsigned char* image=nullptr;
Config config{};
ULONGLONG now=1000,frameNo=1;
const Config& Cfg() noexcept {return config;}
ULONGLONG GameMs() noexcept {return now;}
std::uint64_t GameFrame() noexcept {return frameNo;}
void Log(const char* f,...) noexcept {
    if(!GetEnvironmentVariableA("TRANSPORT_LOG",nullptr,0))return;
    va_list a;va_start(a,f);std::vprintf(f,a);va_end(a);std::printf("\n");
}
bool IsOnlineAuthority(const void*) noexcept {return true;}

struct Obj { alignas(16) unsigned char m[0x2400]; unsigned char ctrl[0x20]; };
Obj truck{},heli{},plane{},soldier[16]{};
alignas(16) unsigned char truckSeats[edf::kSeatStride*5]{},heliSeats[edf::kSeatStride*13]{},planeSeats[edf::kSeatStride*6]{};
unsigned char seatCtrl[6][0x20]{};
float* PosOf(Obj& o) noexcept {return reinterpret_cast<float*>(o.m+kPosition);}
void Place(Obj& o,float x,float y,float z) noexcept {float* p=PosOf(o);p[0]=x;p[1]=y;p[2]=z;}
void MakeObj(Obj& o) noexcept {std::memset(o.m,0,sizeof(o.m));Put<void*>(o.m,kSelfCtrl,o.ctrl);Put<int>(o.ctrl,8,1);}
void MakeVehicle(Obj& o,unsigned char* seats,unsigned count) noexcept {
    MakeObj(o);Put<void*>(o.m,kSeats,seats);Put<std::uint64_t>(o.m,kSeatCount,count);
}

// --- The world model ---
struct SquadModel { Obj* top; int alive; int aboard; Obj* in; mapcmd::Command order; int boards,dismounts,orders; };
SquadModel squads[3]{};
SquadModel* SquadOf(const void* top) noexcept {for(auto& q:squads)if(q.top && q.top->m==top)return &q;return nullptr;}
bool truckDriver=true,heliDriver=true;
float truckPost[3]{},ferryAt[3]{},ferryHover=0.0f;bool ferryOn=false,ferryLand=false,heliGround=false;
int routePosts=0,ferries=0,ferryReleases=0,heliGuards=0,withdrawals=0,canopies=0,canopyFrees=0,jetLeaves=0,moves=0;
mapcmd::Command lastHeliCommand{};
bool withdrawOk=true;

bool IsJet(const void* v) noexcept {return v==plane.m;}
bool IsHelicopter(const void* v) noexcept {return v==heli.m;}
bool NpcDrivable(const unsigned char* v) noexcept {return v==truck.m;}
bool NpcDriver(const unsigned char* v) noexcept {return v==truck.m ? truckDriver : v==heli.m ? heliDriver : v==plane.m;}
bool HeliFerry(const void* v,const float* at,bool land,float hover) noexcept {
    if(v!=heli.m)return false;
    if(!at){ferryOn=false;++ferryReleases;return true;}
    ++ferries;ferryOn=true;ferryLand=land;ferryHover=hover;std::memcpy(ferryAt,at,12);return true;
}
bool HeliGrounded(const void* v) noexcept {return v==heli.m && heliGround;}
int kept=0;
bool HeliKeep(const void* v) noexcept {if(v==heli.m)++kept;return v==heli.m;}
bool HeliCommand(const void* v,const Command& c,const ObjRef&) noexcept {if(v==heli.m){++heliGuards;lastHeliCommand=c;}return v==heli.m;}
bool NpcPrepareVehicleRoutePost(unsigned char* v,const float* at,float) noexcept {
    if(v!=truck.m)return false;
    ++routePosts;std::memcpy(truckPost,at,12);return true;
}
npc::navigation::Result GroundNavigate(npc::navigation::State&,const float* from,const float* to,float stop,std::uint64_t,
                                       float* waypoint,npc::navigation::Profile,Hull) noexcept {
    const float dx=to[0]-from[0],dz=to[2]-from[2],d=std::hypot(dx,dz);
    if(d<=stop){std::memcpy(waypoint,from,12);return npc::navigation::Result::arrived;}
    const float step=std::fmin(20.0f,d);
    waypoint[0]=from[0]+dx/d*step;waypoint[1]=to[1];waypoint[2]=from[2]+dz/d*step;
    return npc::navigation::Result::moving;
}
bool NpcSquadSeats(const void* top,const void* vehicle,SquadSeats* out) noexcept {
    SquadModel* q=SquadOf(top);
    if(!q || !out)return false;
    out->alive=q->alive;out->aboard=q->in && q->in->m==vehicle ? q->aboard : 0;out->onFoot=q->alive-(q->in ? q->aboard : 0);
    return true;
}
int NpcSquadBoardVehicle(const void* top,unsigned char* v) noexcept {
    SquadModel* q=SquadOf(top);
    if(!q)return 0;
    ++q->boards;
    Obj* o=v==truck.m ? &truck : v==heli.m ? &heli : nullptr;
    // They walk to their seats and sit only next to a vehicle at rest (the model: within 45 m).
    const float* vp=PosOf(*o);const float* sp=PosOf(*q->top);
    if(std::hypot(vp[0]-sp[0],vp[2]-sp[2])<=45.0f){q->in=o;q->aboard=q->alive;if(v==truck.m)truckDriver=true;}
    return q->alive;
}
bool dismountStalls=false;   // the squad's get-off not yet done (it is still aboard mid-unload)
int NpcSquadDisembark(const void* top,const unsigned char* vehicle) noexcept {
    SquadModel* q=SquadOf(top);
    if(!q || (q->in && q->in->m!=vehicle))return 0;
    ++q->dismounts;
    if(dismountStalls)return 0;
    if(q->in){const float* vp=PosOf(*q->in);Place(*q->top,vp[0]+5.0f,vp[1],vp[2]);}
    const int off=q->aboard;q->aboard=0;q->in=nullptr;return off;
}
bool NpcSquadSetOrder(const void* top,const mapcmd::Command& c,bool) noexcept {
    SquadModel* q=SquadOf(top);
    if(!q)return false;
    q->order=c;++q->orders;if(c.order==mapcmd::Order::move)++moves;return true;
}
// --- The paratroopers (a plane's stick, a hovering helicopter's riders): seated in its seats, each of a squad and a class
// (npcai.cpp kSoldiers order: 0 Ranger, 1 Wing Diver, 2 Fencer, 3 Air Raider) ---
constexpr int kJumperRows=8;
Obj* jumper[kJumperRows]{};int jumperClass[kJumperRows]{},jumperSquad[kJumperRows]{};bool jumperOut[kJumperRows]{};
int JumperOf(const void* h) noexcept {for(int i=0;i<kJumperRows;++i)if(jumper[i] && jumper[i]->m==h)return i;return -1;}
const void* NpcSquadTopOf(const void* h) noexcept {const int i=JumperOf(h);return i>=0 ? squads[jumperSquad[i]].top->m : nullptr;}
int NpcSoldierClass(const void* h) noexcept {const int i=JumperOf(h);return i>=0 ? jumperClass[i] : -1;}
bool IsSoldierClass(const void* h) noexcept {for(const auto& o:soldier)if(o.m==h)return true;return false;}
bool HumanOnFoot(const unsigned char* h) noexcept {
    if(const int i=JumperOf(h);i>=0)return jumperOut[i];
    const SquadModel* q=SquadOf(h);return !q || q->aboard==0;
}
float* VelOf(Obj& o) noexcept {return reinterpret_cast<float*>(o.m+0x6B0);}
// The ropes (playerjet.cpp RopeMake): made / freed, and where each was last put.
int ropeMakes=0,ropeFrees=0;unsigned char ropeObj[2][0x20]{};
ObjRef RopeMake(const float*) noexcept {const int k=ropeMakes++%2;return ObjRef{ropeObj[k],ropeObj[k]};}
bool RopeMove(const ObjRef&,const float*) noexcept {return true;}
void RopeFree(const ObjRef& r) noexcept {if(r)++ropeFrees;}
// A truck's / helicopter's seated soldiers (LeaveMidUnload): the get-off clears the seat; `refuses` stays (a player).
int seatKicks=0;const void* refuses=nullptr;
bool NpcMoveSeat(unsigned char* v,unsigned from,int to) noexcept {
    if(v==heli.m && to<0) {   // a rider out of the hovering helicopter: out beside its door, its squad one fewer aboard
        unsigned char* seat=SeatAt(v,from);
        const int i=JumperOf(At<const void*>(seat,kSeatRider));
        if(i>=0) {
            jumperOut[i]=true;Put<void*>(seat,kSeatRider,nullptr);Put<void*>(seat,kSeatRiderCtrl,nullptr);++seatKicks;
            const float* hp=PosOf(heli);Place(*jumper[i],hp[0]+(i%2 ? 1.5f : -1.5f),hp[1]-1.0f,hp[2]);
            VelOf(*jumper[i])[0]=VelOf(*jumper[i])[1]=VelOf(*jumper[i])[2]=0.0f;jumper[i]->m[0x711]=0;
            SquadModel& q=squads[jumperSquad[i]];
            if(--q.aboard==0)q.in=nullptr;
            return true;
        }
    }
    if((v==truck.m || v==heli.m) && to<0) {
        unsigned char* seat=SeatAt(v,from);
        const void* h=At<const void*>(seat,kSeatRider);
        if(!h || h==refuses)return false;
        Put<void*>(seat,kSeatRider,nullptr);Put<void*>(seat,kSeatRiderCtrl,nullptr);++seatKicks;
        return true;
    }
    if(v!=plane.m || to>=0)return false;
    unsigned char* seat=SeatAt(v,from);
    for(int i=0;i<kJumperRows;++i)if(jumper[i] && At<const void*>(seat,kSeatRider)==jumper[i]->m) {
        jumperOut[i]=true;Put<void*>(seat,kSeatRider,nullptr);Put<void*>(seat,kSeatRiderCtrl,nullptr);
        reinterpret_cast<float*>(jumper[i]->m+0x6B0)[1]=-30.0f;   // falling out of it
        return true;
    }
    return false;
}
float ground=0.0f;
float GroundClearance(const float* p) noexcept {return p[1]-ground;}
// The riders out of the helicopter fall as bodies do (gravity, and the ground stops them: the walk's support then).
bool jumpersFall=false;
ObjRef ChuteCanopyMake(const float*,const float*) noexcept {++canopies;return ObjRef{&canopies,&canopies};}
bool ChuteCanopyMove(const ObjRef&,const float*,const float*) noexcept {return true;}
void ChuteCanopyFree(const ObjRef& c) noexcept {if(c)++canopyFrees;}
bool JetWithdrawNow(const void* v,const char*) noexcept {if(v==plane.m)++jetLeaves;return v==plane.m;}
// The plane flies its pass line (jet.cpp JetFerry) or not (a plane with no line: it withdraws instead).
bool planeFerries=true;int ferryDones=0;
bool JetFerryDone(const void* v) noexcept {if(v==plane.m && planeFerries)++ferryDones;return v==plane.m && planeFerries;}
float planeVel[3]{};   // m/s: the plane flies straight on at it (Step)
// How many soldiers sat past the driver's seat when it was sent back (Retire / WithdrawGround delete whoever is seated).
int seatedAtWithdraw=0;
bool SupportWithdrawVehicle(const void* v) noexcept {
    ++withdrawals;
    if(v==truck.m || v==heli.m) {
        auto* m=static_cast<unsigned char*>(const_cast<void*>(v));
        for(unsigned s=1;s<SeatCount(m);++s)seatedAtWithdraw+=SeatRider(SeatAt(m,s))!=Rider::none;
    }
    return withdrawOk;
}
bool SupportWithdrawable(const void*) noexcept {return withdrawOk;}
int heliLeaves=0;
bool HeliStartLeaving(const void* v) noexcept {if(v==heli.m)++heliLeaves;return v==heli.m;}
// The auto ride's world (npcai.cpp NpcAutoCarriers, drivegear.cpp / heli.cpp top speeds): the vehicles offered to any
// squad (each with room for it), the truck at 22 m/s, the helicopter at 30.
const void* offered[2]{};int offeredCount=0;
int NpcSquadMembers(const void* top,ObjRef* out,int most) noexcept {
    if(!SquadOf(top) || most<1)return 0;
    out[0]=ObjRef::Of(top);return 1;
}
int NpcAutoCarriers(const void*,const void*,NpcCarrier* out,int most) noexcept {
    int n=0;
    for(int i=0;i<offeredCount && n<most;++i)out[n++]=NpcCarrier{offered[i],8,4,NpcDriver(static_cast<const unsigned char*>(offered[i]))};
    return n;
}
float VehicleTopSpeed(const void* v) noexcept {return v==truck.m ? 22.0f : 0.0f;}
float HeliTopSpeed(const void* v) noexcept {return v==heli.m ? 30.0f : 0.0f;}
}  // namespace crew

namespace {
using namespace crew;
int checks=0,failed=0;
void Check(bool ok,const char* what,double a=0.0,double b=0.0) {
    ++checks;
    if(!ok){++failed;std::printf("FAIL %s (%g, %g)\n",what,a,b);}
}
// A frame of the world: the truck drives to its post, the helicopter flies its ferry and lands, those aboard ride along.
void Step(int frames=1) {
    for(int f=0;f<frames;++f) {
        now+=16;++frameNo;
        TransportTick();
        float* tp=PosOf(truck);
        if(truckDriver) {
            const float dx=truckPost[0]-tp[0],dz=truckPost[2]-tp[2],d=std::hypot(dx,dz);
            const float step=std::fmin(d,0.25f);   // 15 m/s
            if(d>0.01f){tp[0]+=dx/d*step;tp[2]+=dz/d*step;}
        }
        float* hp=PosOf(heli);
        if(ferryOn && heliDriver) {
            const float goal[3]={ferryAt[0],ferryLand ? ferryAt[1] : ferryAt[1]+(ferryHover>0.0f ? ferryHover : 40.0f),ferryAt[2]};
            const float dx=goal[0]-hp[0],dy=goal[1]-hp[1],dz=goal[2]-hp[2],d=std::sqrt(dx*dx+dy*dy+dz*dz);
            const float step=std::fmin(d,0.5f);   // 30 m/s
            if(d>0.01f){hp[0]+=dx/d*step;hp[1]+=dy/d*step;hp[2]+=dz/d*step;}
            heliGround=ferryLand && std::fabs(hp[1]-ferryAt[1])<0.5f && std::hypot(hp[0]-ferryAt[0],hp[2]-ferryAt[2])<1.0f;
        }
        float* pp=PosOf(plane);
        for(int i=0;i<3;++i)pp[i]+=planeVel[i]*0.016f;
        for(auto& q:squads)if(q.top && q.in && q.aboard>0){const float* vp=PosOf(*q.in);Place(*q.top,vp[0],vp[1],vp[2]);}
        if(jumpersFall)for(int i=0;i<kJumperRows;++i) {
            if(!jumper[i] || !jumperOut[i] || jumper[i]->m[0x711])continue;
            float* p=PosOf(*jumper[i]);float* v=VelOf(*jumper[i]);
            for(int k=0;k<3;++k)p[k]+=v[k]*0.016f;
            v[1]-=9.8f*0.016f;
            if(p[1]<=ground){p[1]=ground;v[0]=v[1]=v[2]=0.0f;jumper[i]->m[0x711]=1;}
        }
    }
}
void Reset() {
    ResetTransports();
    for(auto& q:squads)q=SquadModel{};
    truckDriver=heliDriver=true;ferryOn=ferryLand=heliGround=false;
    routePosts=ferries=ferryReleases=heliGuards=withdrawals=canopies=canopyFrees=jetLeaves=moves=heliLeaves=0;withdrawOk=true;
    ropeMakes=ropeFrees=0;jumpersFall=false;ground=0.0f;ferryHover=0.0f;
    for(int i=0;i<kJumperRows;++i){jumper[i]=nullptr;jumperOut[i]=false;jumperClass[i]=0;jumperSquad[i]=0;}
    planeFerries=true;ferryDones=0;planeVel[0]=planeVel[1]=planeVel[2]=0.0f;
    seatKicks=seatedAtWithdraw=0;refuses=nullptr;dismountStalls=false;offeredCount=0;
    std::memset(truckSeats,0,sizeof(truckSeats));std::memset(heliSeats,0,sizeof(heliSeats));
}
bool Done(const void* top) noexcept {for(const auto& t:trips)for(int i=0;i<t.count;++i)if(t.riders[i].top.obj==top)return false;return true;}

void CombatCrewStaysAboard() {
    Reset();
    MakeVehicle(truck,truckSeats,2);
    MakeObj(soldier[0]);
    Put<std::uint64_t>(SeatAt(truck.m,1),kSeatWeaponCount,1);
    Check(!TransportPair(soldier[0].m,truck.m),"a driver and gunner do not turn a combat vehicle into a transport");
    Put<std::uint64_t>(SeatAt(truck.m,1),kSeatWeaponCount,0);
    Check(TransportPair(soldier[0].m,truck.m),"the same chassis with a passenger seat can transport a squad");
}

void GroundTrip() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,150,0,0);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    Check(TransportPair(soldier[0].m,truck.m),"a squad paired with a truck");
    Check(TransportOf(soldier[0].m)==truck.m,"its transport");
    const mapcmd::Command nearOrder{mapcmd::Order::move,{0,0,150}};
    Check(!TransportOrder(soldier[0].m,nearOrder),"on foot, a near order: they walk");
    const mapcmd::Command farOrder{mapcmd::Order::attackMove,{0,0,800}};
    // 2026-10-10 "站原地冷暴力我": no vehicle is sent for a squad on foot; it walks (and is not held in place).
    Check(!TransportOrder(soldier[0].m,farOrder) && squads[0].orders==0 && routePosts==0,
          "on foot, a far order: they walk too (no truck sent, no hold)");
    squads[0].in=&truck;squads[0].aboard=4;Place(truck,0,0,0);Place(soldier[0],0,0,0);
    Check(TransportOrder(soldier[0].m,farOrder),"aboard, a far order goes by the truck");
    for(int i=0;i<20000 && !Done(soldier[0].m);++i)Step();
    Check(Done(soldier[0].m),"the trip ends");
    Check(squads[0].dismounts>0,"they got off",squads[0].dismounts);
    const float* tp=PosOf(truck);
    Check(std::fabs(tp[2]-760.0f)<10.0f && std::fabs(tp[0])<10.0f,"the truck stopped 40 m short of the point",tp[0],tp[2]);
    Check(squads[0].order.order==mapcmd::Order::attackMove && squads[0].order.at[2]==800.0f,"off, the squad carries out its attack-move");
    Check(squads[0].aboard==0 && TransportOf(soldier[0].m)==truck.m,"on foot, still paired with the truck waiting there");
    // Aboard, a near order: they ride to it (here: get off where it stands).
    squads[0].in=&truck;squads[0].aboard=4;
    Check(TransportOrder(soldier[0].m,mapcmd::Command{mapcmd::Order::guard,{0,0,780}}),"aboard, even a near order goes by it");
    for(int i=0;i<2000 && !Done(soldier[0].m);++i)Step();
    Check(Done(soldier[0].m) && squads[0].aboard==0,"...they get off at once and guard the point");
}

void EmptyTruck() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,300,0,0);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    truckDriver=false;
    TransportPair(soldier[0].m,truck.m);
    // No longer sent off to an empty truck 300 m away: the far order is theirs to walk.
    Check(!TransportOrder(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,900}}),"on foot: the empty truck takes no order");
    for(int i=0;i<10;++i)Step();
    Check(moves==0 && squads[0].orders==0,"nobody sent walking to the truck");
}

// A crewed truck that found no way on (support_dispatch.cpp: stuck): its passengers off where it stands, each to guard
// the point (they walk the rest), and it goes back (2026-10-10 "载具送过来以后就会直接回去").
void DeliverHere() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,0,0,0);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,4,&truck,{},0,0,0};
    const void* tops[1]={soldier[0].m};const float target[3]={0,0,600};
    Check(TransportDeliver(truck.m,tops,1,target,true),"a stuck truck hands over its passengers where it stands");
    for(int i=0;i<2000 && !Done(soldier[0].m);++i)Step();
    Check(Done(soldier[0].m) && squads[0].aboard==0 && std::hypot(PosOf(truck)[0],PosOf(truck)[2])<2.0f,
          "they got off where it stood (it did not drive on)",PosOf(truck)[2]);
    Check(squads[0].order.order==mapcmd::Order::guard && squads[0].order.at[2]==600.0f,"each walks on to guard the point");
    Check(withdrawals==1 && !TransportOf(soldier[0].m),"delivered: it goes back, no longer their transport");
}

// A support delivery's squad leaves the trip while still aboard (2026-10-11 review: an engage / stop / passenger-only
// DISMOUNT / a merge takes it off the trip's list, npcai.cpp -> TransportCancel): the trip ends with nobody listed. The
// vehicle must not go back with them seated (Retire / WithdrawGround delete whoever is): everyone past the driver's seat
// is put off first, and while one will not get off it does not go back at all.
unsigned char riderCtrl[13][0x20]{};
void SeatIn(unsigned char* v,unsigned seat,Obj& who) noexcept {
    unsigned char* s=SeatAt(v,seat);
    Put<void*>(s,kSeatRider,who.m);Put<void*>(s,kSeatRiderCtrl,riderCtrl[seat]);Put<int>(riderCtrl[seat],8,1);
}
int Passengers(unsigned char* v) noexcept {
    int n=0;for(unsigned s=1;s<SeatCount(v);++s)n+=SeatRider(SeatAt(v,s))!=Rider::none;return n;
}
// soldier[3] drives `o`, soldier[4..7] (top: soldier[4]) its delivered squad, still aboard mid-unload.
void Aboard(Obj& o,unsigned char* seats,unsigned count) {
    Reset();
    MakeVehicle(o,seats,count);Place(o,0,0,0);
    for(int i=3;i<8;++i)MakeObj(soldier[i]);
    squads[0]={&soldier[4],4,4,&o,{},0,0,0};
    for(unsigned s=0;s<5;++s)SeatIn(o.m,s,soldier[3+s]);
    dismountStalls=true;
}
void LeaveMidUnload() {
    const void* tops[1]={soldier[4].m};const float target[3]={0,0,600};
    Aboard(truck,truckSeats,5);
    Check(TransportDeliver(truck.m,tops,1,target,true),"a truck delivers its squad where it stands");
    Step(5);
    Check(!Done(soldier[4].m) && squads[0].dismounts>0 && Passengers(truck.m)==4 && withdrawals==0,"mid-unload: they are still aboard");
    TransportCancel(soldier[4].m);   // an engage order: the squad leaves the trip, the last one on it
    Check(Done(soldier[4].m) && withdrawals==1,"the trip over: the truck goes back");
    Check(seatedAtWithdraw==0 && Passengers(truck.m)==0 && seatKicks==4,
          "...with every passenger seat emptied first (nobody taken home to be deleted)",seatedAtWithdraw,seatKicks);
    Check(SeatRider(SeatAt(truck.m,0))!=Rider::none && !TransportOf(soldier[4].m),"its driver stays at the wheel, the pair gone");
    // One who will not get off (a player sits there): it does not go back.
    Aboard(truck,truckSeats,5);refuses=soldier[7].m;
    TransportDeliver(truck.m,tops,1,target,true);
    Step(5);
    TransportCancel(soldier[4].m);
    Check(Done(soldier[4].m) && withdrawals==0 && Passengers(truck.m)==1 && TransportOf(soldier[4].m)==truck.m,
          "someone still aboard who will not get off: it stays where it is, still their transport",withdrawals,Passengers(truck.m));
    // A landed helicopter alike.
    Aboard(heli,heliSeats,13);heliGround=true;
    Check(TransportDeliver(heli.m,tops,1,target,true),"a landed helicopter delivers its squad where it stands");
    Step(5);
    Check(!Done(soldier[4].m) && Passengers(heli.m)==4,"mid-unload: still aboard the helicopter");
    TransportSucceed(soldier[4].m,nullptr);   // its remnant joins another squad: off the trip as any other order
    Check(withdrawals==1 && seatedAtWithdraw==0 && Passengers(heli.m)==0,"the helicopter goes back empty",withdrawals,seatedAtWithdraw);
}

// Two squads of four aboard the helicopter, seated past its pilot: squad 0 two Rangers, a Wing Diver and a Fencer; squad 1
// Air Raiders and Rangers.
void SeatAssault() {
    MakeVehicle(heli,heliSeats,13);Place(heli,-1400,150,0);heliGround=false;
    MakeObj(soldier[0]);MakeObj(soldier[1]);
    squads[0]={&soldier[0],4,4,&heli,{},0,0,0};squads[1]={&soldier[1],4,4,&heli,{},0,0,0};
    const int classes[kJumperRows]={0,1,2,0,3,0,3,0};
    for(int i=0;i<kJumperRows;++i) {
        MakeObj(soldier[8+i]);jumper[i]=&soldier[8+i];jumperOut[i]=false;jumperClass[i]=classes[i];jumperSquad[i]=i/4;
        unsigned char* seat=SeatAt(heli.m,static_cast<unsigned>(i+1));
        Put<void*>(seat,kSeatRider,jumper[i]->m);Put<void*>(seat,kSeatRiderCtrl,soldier[8+i].ctrl);
        Place(*jumper[i],-1400,150,0);
    }
    jumpersFall=true;
}

// 2026-11-21 「突击索降」 and the rest by class: the helicopter does not land; it hovers kRopeHeight over the drop point and
// they go down one after another, Rangers / Air Raiders down a rope, the Wing Diver on her jets, the Fencer free.
void HeliAssault() {
    Reset();
    SeatAssault();
    const void* tops[2]={soldier[0].m,soldier[1].m};
    const float target[3]={0,0,0};
    Check(TransportDeliver(heli.m,tops,2,target),"a helicopter assault handed over (two squads aboard)");
    Check(TransportOf(soldier[1].m)==heli.m,"both paired with it");
    Check(kept>0,"its helicopter kept for them (no leaving for fuel or ammo)");
    bool everGrounded=false,jetsHeld=false,ropeHeight=true,withdrewDuringRappel=false;
    int ropeFrames=0;float fencerFastest=0.0f,ranger=0.0f,fencer=0.0f;
    float firstOutAt[3]{};bool firstOut=false;
    for(int i=0;i<40000 && !(Done(soldier[0].m) && Done(soldier[1].m));++i) {
        const bool rangerFalling=jumperOut[0] && !jumper[0]->m[0x711],fencerFalling=jumperOut[2] && !jumper[2]->m[0x711];
        if(rangerFalling)ranger=PosOf(*jumper[0])[1];
        if(fencerFalling)fencer=PosOf(*jumper[2])[1];
        Step();
        everGrounded=everGrounded || heliGround;
        if(!firstOut && jumperOut[0]){firstOut=true;std::memcpy(firstOutAt,PosOf(heli),12);}
        if(seatKicks>0 && ferryHover!=transport::kRopeHeight)ropeHeight=false;
        if(withdrawals) {
            for(int j=0;j<kJumperRows;++j) {
                const auto descent=transport::DescentOf(NpcSoldierClass(jumper[j]->m),true);
                if(descent==transport::Descent::rope &&
                   GroundClearance(PosOf(*jumper[j]))>=kChuteLand)withdrewDuringRappel=true;
            }
        }
        // A frame's way down the rope: its sink (gravity's share comes after the descent's own step in this model).
        if(rangerFalling && !jumper[0]->m[0x711] && std::fabs(ranger-PosOf(*jumper[0])[1]-transport::kRopeSink*0.016f)<0.005f)++ropeFrames;
        if(fencerFalling && !jumper[2]->m[0x711])fencerFastest=std::fmax(fencerFastest,(fencer-PosOf(*jumper[2])[1])/0.016f);
        if(jumperOut[1] && !jumper[1]->m[0x711]) {   // the Wing Diver's intent after her AI's Think (npcai.cpp)
            jumper[1]->m[0xD76]=jumper[1]->m[0xD77]=0;
            TransportJumperIntent(jumper[1]->m);
            jetsHeld=jetsHeld || jumper[1]->m[0xD77];
        }
    }
    Check(Done(soldier[0].m) && Done(soldier[1].m),"the assault ends");
    Check(firstOut && !everGrounded,"they went down from a hover: it never landed");
    Check(std::hypot(firstOutAt[0]+60.0f,firstOutAt[2])<transport::kHoverNear && std::fabs(firstOutAt[1]-transport::kRopeHeight)<1.0f,
          "the hover 60 m short of the point at the rope height",firstOutAt[0],firstOutAt[1]);
    Check(ropeHeight,"held at the rope height while they go down");
    Check(!withdrewDuringRappel,"the helicopter waits until its rope riders are down");
    Check(seatKicks==8 && squads[0].dismounts==squads[1].dismounts,"all eight out of their seats, one by one",seatKicks);
    Check(ropeFrames>60,"a Ranger down the rope at its sink",ropeFrames);
    Check(ropeMakes>=1 && ropeMakes<=2,"a rope or two under its doors (riders share them)",ropeMakes);
    Check(fencerFastest>12.0f,"the Fencer falls free (no rope, no canopy)",fencerFastest);
    Check(jetsHeld,"the Wing Diver's jets: the jump held by her intent");
    Check(canopies==0,"no canopy from a helicopter");
    Check(squads[0].order.order==mapcmd::Order::guard && squads[1].order.order==mapcmd::Order::guard,"each guards the point");
    // 2026-10-10 "载具送过来以后就会直接回去": once they are off it goes back, no longer their transport.
    Check(withdrawals==1 && !TransportOf(soldier[0].m) && !TransportOf(soldier[1].m),"delivered: the helicopter goes back, the pairs gone");
    Check(!TransportOrder(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,1200}}),"a later far order: they walk");
    for(int i=0;i<400;++i)Step();
    for(int i=0;i<kJumperRows;++i)Check(jumper[i]->m[0x711]!=0,"each down on the ground",i);
    Check(ropeFrees==ropeMakes,"the ropes go once unused",ropeFrees,ropeMakes);
}

// No hover to be had (the ground under the drop point is within kHoverLow of the rope height): it lands them instead.
void HeliHoverNeverHeld() {
    Reset();
    SeatAssault();
    ground=transport::kRopeHeight-transport::kHoverLow+1.0f;
    for(auto& q:squads)if(q.top)Place(*q.top,-1400,150,0);
    const void* tops[2]={soldier[0].m,soldier[1].m};
    const float target[3]={0,0,0};
    TransportDeliver(heli.m,tops,2,target);
    bool landedFirst=true;int kicksAloft=0;
    for(int i=0;i<40000 && !(Done(soldier[0].m) && Done(soldier[1].m));++i) {
        const int kicks=seatKicks;
        Step();
        if(!heliGround)kicksAloft+=seatKicks-kicks;
        if((squads[0].dismounts || squads[1].dismounts) && !heliGround && ferryOn)landedFirst=false;
    }
    Check(Done(soldier[0].m) && Done(soldier[1].m) && kicksAloft==0 && ropeMakes==0,"no hover: nobody went down a rope",kicksAloft);
    Check(squads[0].dismounts>0 && landedFirst,"it landed them instead, then they got off");
    Check(withdrawals==1,"and went back");
}

void Withdraw() {
    Reset();
    MakeVehicle(heli,heliSeats,13);Place(heli,0,0,0);heliGround=true;MakeObj(soldier[0]);
    squads[0]={&soldier[0],4,4,&heli,{},0,0,0};
    TransportPair(soldier[0].m,heli.m);
    Check(TransportWithdrawable(soldier[0].m),"a support helicopter is a transport WITHDRAW sends off");
    Check(TransportWithdraw(soldier[0].m)==NpcCommandReason::none,"WITHDRAW with the squad aboard a landed helicopter");
    Check(squads[0].aboard==0 && withdrawals==1 && !TransportOf(soldier[0].m),"they got off first, it left, the pair is gone");
    Reset();
    MakeVehicle(heli,heliSeats,13);Place(heli,0,100,0);heliGround=false;MakeObj(soldier[0]);
    squads[0]={&soldier[0],4,4,&heli,{},0,0,0};
    TransportPair(soldier[0].m,heli.m);
    Check(TransportWithdraw(soldier[0].m)==NpcCommandReason::noTransport && withdrawals==0 && squads[0].aboard==4,
          "aloft with the squad aboard: refused (it would fly off with them)");
    heliGround=true;withdrawOk=false;
    Check(!TransportWithdrawable(soldier[0].m) && TransportOf(soldier[0].m)==heli.m,
          "not a support vehicle: paired, but no transport WITHDRAW sends off (a recruited squad's WITHDRAW dismisses it)");
    Check(TransportWithdraw(soldier[0].m)==NpcCommandReason::noTransport && TransportOf(soldier[0].m)==heli.m && withdrawals==0,
          "not a support vehicle: refused before anything is sent off, the pair kept");
    Check(TransportWithdraw(soldier[1].m)==NpcCommandReason::noTransport && !TransportWithdrawable(soldier[1].m),"no transport: refused");
}

void Succession() {
    Reset();
    MakeVehicle(truck,truckSeats,5);MakeObj(soldier[0]);MakeObj(soldier[1]);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    TransportPair(soldier[0].m,truck.m);
    TransportSucceed(soldier[0].m,soldier[1].m);
    Check(TransportOf(soldier[1].m)==truck.m && !TransportOf(soldier[0].m),"its new leader keeps the truck");
    TransportSucceed(soldier[1].m,nullptr);
    Check(!TransportOf(soldier[1].m),"joined another squad: the pair is gone");
    Check(!TransportPair(soldier[3].m,plane.m),"a plane is no squad's transport");
}

// The plane's stick of four aboard, flying +x at `speed` from `x`, its track `across` m off the point at the origin.
void Stick(float x,float across,float speed) {
    Reset();
    MakeVehicle(plane,planeSeats,5);Place(plane,x,150,across);planeVel[0]=speed;
    MakeObj(soldier[0]);squads[0]={&soldier[0],4,4,&plane,{},0,0,0};
    for(int i=0;i<4;++i) {
        // A Ranger, an Air Raider, a Wing Diver and a Fencer.
        MakeObj(soldier[8+i]);jumper[i]=&soldier[8+i];jumperOut[i]=false;jumperClass[i]=i==0 ? 0 : i==1 ? 3 : i==2 ? 1 : 2;jumperSquad[i]=0;
        unsigned char* seat=SeatAt(plane.m,static_cast<unsigned>(i+1));
        Put<void*>(seat,kSeatRider,jumper[i]->m);Put<void*>(seat,kSeatRiderCtrl,seatCtrl[i]);Put<int>(seatCtrl[i],8,1);
        Place(*jumper[i],0,150,0);
    }
}

void Paradrop() {
    // On its line over the point (ferry_line.h): the stick starts StickLead short of it (2026-10-10: it began anywhere
    // within 400 m, and 288 m abeam landed 250-400 m off), so it lands centred on the point.
    const float speed=98.0f,lead=transport::StickLead(speed,4,kChuteBleed);
    Stick(-1500,0,speed);
    const float target[3]={0,0,0};
    Check(TransportParadrop(plane.m,target),"a paratroop drop over the point");
    Step(10);
    Check(!jumperOut[0],"nobody out far from the point");
    float firstAt=1e9f;
    for(int i=0;i<2000 && !jumperOut[0];++i){Step();if(jumperOut[0])firstAt=-PosOf(plane)[0];}
    Check(jumperOut[0] && !jumperOut[1],"the first jumps, one at a time");
    Check(firstAt<=lead+2.0f && firstAt>=lead-speed*transport::kStickWindowS,"the stick starts its lead short of the point",firstAt,lead);
    // Where it lands: the stick's middle jumper (the 2.5th of 4) carried its drift (speed / bleed) on: over the point.
    const float middle=-firstAt+1.5f*speed*static_cast<float>(transport::kJumpEveryMs)*0.001f+transport::kJumpInherit*speed/kChuteBleed;
    Check(std::fabs(middle)<speed*0.1f,"the stick lands centred on the point",middle);
    for(int i=0;i<200;++i)Step();
    Check(jumperOut[1] && jumperOut[2] && jumperOut[3],"the stick goes on");
    Check(ferryDones==1 && jetLeaves==0 && squads[0].order.order==mapcmd::Order::guard,
          "all out: the plane flies on along its line to be deleted off the map, the squad guards the point");
    // Under the canopy: falling no faster than the sink; the Wing Diver (her jets) and the Fencer (a hard landing) have none.
    for(int i=0;i<4;++i)reinterpret_cast<float*>(jumper[i]->m+0x6B0)[1]=-40.0f;
    Step(1);
    Check(canopies==2,"a canopy over the Ranger and the Air Raider only",canopies);
    Check(VelOf(*jumper[0])[1]==-6.0f && VelOf(*jumper[1])[1]==-6.0f,"the fall held to 6 m/s under a canopy");
    Check(VelOf(*jumper[2])[1]==-40.0f,"the Wing Diver's fall her own (her jets are her intent)");
    Check(VelOf(*jumper[3])[1]==-transport::kHardFallMost,"the Fencer's free fall held at the hard-fall most",VelOf(*jumper[3])[1]);
    for(int i=0;i<4;++i)Place(*jumper[i],0,0.5f,0);
    Step(30);
    Check(canopyFrees==2,"down: the canopies gone",canopyFrees);
    // A pass 150 m abeam: no stick (the line brings it over the point on the next); a pass that is past the window: none.
    Stick(-1500,150,speed);TransportParadrop(plane.m,target);
    for(int i=0;i<1500;++i)Step();
    Check(!jumperOut[0],"no stick from a pass that goes by abeam");
    Stick(-20,0,speed);TransportParadrop(plane.m,target);
    for(int i=0;i<100;++i)Step();
    Check(!jumperOut[0],"no stick once past the window (the next pass)");
    // A plane that flies no line (JetFerry refused): all out, it withdraws.
    Stick(-1000,0,speed);planeFerries=false;TransportParadrop(plane.m,target);
    for(int i=0;i<2000 && !jumperOut[3];++i)Step();
    Step(5);
    Check(jumperOut[3] && jetLeaves==1 && ferryDones==0,"no line: all out, it withdraws");
}

// A new far order for a squad on a trip under way: the trip goes there instead (not to the first order's drop point).
void ReOrder() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,0,0,0);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,4,&truck,{},0,0,0};
    TransportPair(soldier[0].m,truck.m);
    Check(TransportOrder(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,800}}),"aboard, a far order");
    Step(200);
    Check(PosOf(truck)[2]>20.0f,"under way to the first point",PosOf(truck)[2]);
    Check(TransportOrder(soldier[0].m,mapcmd::Command{mapcmd::Order::guard,{800,0,0}}),"re-ordered on the way");
    for(int i=0;i<40000 && !Done(soldier[0].m);++i)Step();
    const float* tp=PosOf(truck);
    Check(Done(soldier[0].m) && std::hypot(tp[0]-800.0f,tp[2])<50.0f,"the truck went to the new point",tp[0],tp[2]);
    Check(squads[0].order.order==mapcmd::Order::guard && squads[0].order.at[0]==800.0f,"off, the squad carries out the new order");
}

// A squad's top dies mid-trip and its remnant joins another squad: its trip ends as any other order ends it (the
// helicopter's ferry let go: it does not fly on to the drop point empty).
void SuccessionMidTrip() {
    Reset();
    MakeVehicle(heli,heliSeats,13);Place(heli,-1400,150,0);heliGround=false;MakeObj(soldier[0]);
    squads[0]={&soldier[0],4,4,&heli,{},0,0,0};
    const void* tops[1]={soldier[0].m};const float target[3]={0,0,0};
    TransportDeliver(heli.m,tops,1,target);
    Step(20);
    Check(ferryOn && !Done(soldier[0].m),"flying them in");
    TransportSucceed(soldier[0].m,nullptr);
    Check(Done(soldier[0].m) && !ferryOn && heliGuards>0 && withdrawals==0,
          "the trip over in the air: its ferry let go, it guards where it is (it does not fly off with anyone aboard)");
}

// The stick's squads are kept by identity: a top freed and its memory reused before the plane is empty gets no order.
void ParadropReusedTop() {
    Stick(-400,0,98.0f);planeFerries=false;
    for(int i=0;i<4;++i)jumperClass[i]=0;
    const float target[3]={0,0,0};
    TransportParadrop(plane.m,target);
    for(int i=0;i<400 && !jumperOut[3];++i)Step();
    Check(jumperOut[3] && jetLeaves==0,"the last one out, the plane not yet gone");
    unsigned char other[0x20]{};Put<void*>(soldier[0].m,kSelfCtrl,other);   // freed, another object there now
    const int orders=squads[0].orders;
    Step(5);
    Check(jetLeaves==1 && squads[0].orders==orders,"all out: the plane leaves, no order to what lives at the old top",squads[0].orders,orders);
}
// The auto ride (test site #45 4): a far move on foot takes the crewed truck nearby; the squad is not held until the truck
// is close; it rides, gets off short of the point and carries out its move. A near order and a squad already given the
// truck elsewhere walk.
void AutoRide() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,100,0,0);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    MakeObj(soldier[1]);Place(soldier[1],0,0,-10);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};squads[1]={&soldier[1],4,0,nullptr,{},0,0,0};
    offered[0]=truck.m;offeredCount=1;
    TransportAutoRide(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,100}});
    Step();
    Check(Done(soldier[0].m) && TransportOf(soldier[0].m)==nullptr,"a near move: they walk (no vehicle weighed)");
    // Two squads ordered in one frame, one truck: it goes to the one that gains more (the farther order); the other walks.
    TransportAutoRide(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,1500}});
    TransportAutoRide(soldier[1].m,mapcmd::Command{mapcmd::Order::move,{0,0,700}});
    Step();
    Check(!Done(soldier[0].m) && TransportOf(soldier[0].m)==truck.m,"a far move: the squad takes the crewed truck");
    Check(Done(soldier[1].m) && TransportOf(soldier[1].m)==nullptr,"one truck, two squads: the other walks (no grabbing)");
    Check(squads[0].orders==0,"not held: it walks on while the truck comes",squads[0].orders);
    int heldAt=-1;
    for(int i=0;i<20000 && !Done(soldier[0].m);++i) {
        Step();
        if(heldAt<0 && squads[0].orders>0)heldAt=i;
    }
    Check(heldAt>0,"stopped for the truck only once it came near",heldAt);
    Check(Done(soldier[0].m) && squads[0].dismounts>0,"the trip ends: they got off",squads[0].dismounts);
    const float* tp=PosOf(truck);
    Check(std::fabs(tp[2]-1460.0f)<15.0f,"the truck stopped 40 m short of the point",tp[0],tp[2]);
    Check(squads[0].order.order==mapcmd::Order::move && squads[0].order.at[2]==1500.0f,"off, the squad carries out its move");
    Check(TransportOf(soldier[0].m)==nullptr,"the borrowed truck let go with its trip");
    // Another order cancels a pending ask (it never got its vehicle).
    Place(truck,100,0,0);Place(soldier[0],0,0,0);
    TransportAutoRide(soldier[1].m,mapcmd::Command{mapcmd::Order::move,{0,0,1500}});
    TransportCancel(soldier[1].m);
    Step();
    Check(Done(soldier[1].m) && TransportOf(soldier[1].m)==nullptr,"an order after it: the ask is dropped");
    // The truck let go is free for another squad (no stale pair holding it); another order mid-pickup lets it go again.
    TransportAutoRide(soldier[1].m,mapcmd::Command{mapcmd::Order::move,{0,0,1500}});
    Step();
    Check(!Done(soldier[1].m) && TransportOf(soldier[1].m)==truck.m,"the truck the first squad rode: the next squad gets it");
    TransportCancel(soldier[1].m);
    Check(Done(soldier[1].m) && TransportOf(soldier[1].m)==nullptr,"another order mid-pickup: the borrowed truck let go");
    // Far off, a crewed helicopter: it comes for them.
    Reset();
    MakeVehicle(heli,heliSeats,13);Place(heli,100,0,0);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    offered[0]=heli.m;offeredCount=1;
    TransportAutoRide(soldier[0].m,mapcmd::Command{mapcmd::Order::attackMove,{0,0,3000}});
    Step();
    Check(TransportOf(soldier[0].m)==heli.m && !Done(soldier[0].m),"3 km: a crewed helicopter comes for them");
}
// The player's own pairing is not the auto ride's: a trip in it leaves it paired, and no other vehicle is borrowed over it.
void AutoRideOwnTransport() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,100,0,0);MakeVehicle(heli,heliSeats,13);Place(heli,50,0,0);
    MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    Check(TransportPair(soldier[0].m,truck.m),"paired by the player");
    offered[0]=heli.m;offered[1]=truck.m;offeredCount=2;
    TransportAutoRide(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,3000}});
    Step();
    Check(!Done(soldier[0].m) && TripOf(truck.m)!=nullptr && TripOf(heli.m)==nullptr,"its own truck, not the helicopter over it");
    for(int i=0;i<30000 && !Done(soldier[0].m);++i)Step();
    Check(Done(soldier[0].m) && squads[0].dismounts>0,"the trip in its own truck ends",squads[0].dismounts);
    Check(TransportOf(soldier[0].m)==truck.m,"the player's pairing stays after the trip");
}
// The vehicle comes while the squad walks on: near them it is weighed again from where they are. Still worth it: the drop
// point from there (not from where the truck set out, which lies past the point: it would drive back); the pickup limited
// by the estimate. Near their point by then: the trip is dropped and they walk on.
void AutoRideChase() {
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,0,0,2700);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    offered[0]=truck.m;offeredCount=1;
    TransportAutoRide(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,2500}});
    Step();
    const Trip* t=TripOf(truck.m);
    Check(t && t->t.drop[2]>2500.0f,"set out from beyond the point: its first drop lies past it",t ? t->t.drop[2] : 0.0f);
    const transport::Option o{Carrier::ground,2700.0f,200.0f,22.0f,true};
    const float budget=transport::PickupBudget(o,2500.0f,4.0f,tuning.groundStandoff);
    Check(t && t->t.pickupMs!=tuning.pickupMs && std::fabs(double(t->t.pickupMs)-budget*1000.0)<1500.0,
          "the pickup limit from the estimate, not the fixed one",t ? double(t->t.pickupMs) : 0.0,budget*1000.0);
    Place(soldier[0],0,0,1200);   // they walked on meanwhile
    for(int i=0;i<30000 && !Done(soldier[0].m);++i)Step();
    Check(Done(soldier[0].m) && squads[0].dismounts>0,"picked up where they got to and taken on",squads[0].dismounts);
    const float* tp=PosOf(truck);
    Check(std::fabs(tp[2]-2460.0f)<15.0f,"dropped 40 m short of the point from their side (no driving back)",tp[2]);
    Check(TransportOf(soldier[0].m)==nullptr,"the borrowed truck let go at the end");
    // Near the point by the time the truck is near them: riding no longer pays; they walk on with their move.
    Reset();
    MakeVehicle(truck,truckSeats,5);Place(truck,0,0,2700);MakeObj(soldier[0]);Place(soldier[0],0,0,0);
    squads[0]={&soldier[0],4,0,nullptr,{},0,0,0};
    offered[0]=truck.m;offeredCount=1;
    TransportAutoRide(soldier[0].m,mapcmd::Command{mapcmd::Order::move,{0,0,2500}});
    Step();
    Check(!Done(soldier[0].m) && TransportOf(soldier[0].m)==truck.m,"a far move: the truck comes for them");
    Place(soldier[0],0,0,2400);
    for(int i=0;i<30000 && !Done(soldier[0].m);++i)Step();
    Check(Done(soldier[0].m) && squads[0].boards==0,"100 m from the point when it came: no boarding");
    Check(squads[0].order.order==mapcmd::Order::move && squads[0].order.at[2]==2500.0f,"they walk on with their move (not held)");
    Check(TransportOf(soldier[0].m)==nullptr,"the dropped ride's truck let go");
}
}  // namespace

int main() {
    image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1800000,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
    CombatCrewStaysAboard();
    GroundTrip();EmptyTruck();DeliverHere();HeliAssault();HeliHoverNeverHeld();Withdraw();Succession();Paradrop();ReOrder();SuccessionMidTrip();ParadropReusedTop();LeaveMidUnload();AutoRide();AutoRideOwnTransport();AutoRideChase();
    std::printf("transport_runtime: %d checks, %d failed\n",checks,failed);
    return failed ? 1 : 0;
}
