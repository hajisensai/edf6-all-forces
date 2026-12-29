// Private holder, empty application entry point. The native property
// lookup and E84620 body/motion/previous-box move are real. We supply
// the game root, control and projectile records for the same exchange
// module compiled into the plug-in. No process or live memory is used.
namespace exchangetest {
namespace sw=crew::streamworld;
using Id=std::uint32_t;
constexpr unsigned kPosition=0x90,kHp=0x2F8,kTeam=0x314,kBulletCore=0x140,kCoreDamage=0x780;
constexpr unsigned kMostBodies=1u<<20,kBodyShape=0x78;
constexpr unsigned kDead=0x2E8,kHumanVehicle=0x1548,kHumanVehicleCtrl=0x1550;
constexpr unsigned kSeats=0x608,kSeatCount=0x618,kSeatStride=0x340,kSeatRider=0x260,kSeatRiderCtrl=0x268;
const void* passenger=nullptr;
bool IsPlayerClassSoldier(const void* object){return object && object==passenger;}
template<class T>T At(const Byte* p,std::size_t off) {
    T v;std::memcpy(&v,p+off,sizeof v);return v;
}
template<class T>void Set(Byte* p,std::size_t off,T v){std::memcpy(p+off,&v,sizeof v);}
struct ObjRef {
    explicit operator bool()const{return obj!=nullptr;}
    const void* obj=nullptr;
    const void* ctrl=nullptr;
    static ObjRef Of(const void* p) {return {p,At<const void*>(static_cast<const Byte*>(p),0x30)};}
};
struct WeakRef:ObjRef {
    WeakRef& operator=(ObjRef r){obj=r.obj;ctrl=r.ctrl;return *this;}
    bool Is(const void* p)const{return obj==p && p && ObjRef::Of(p).ctrl==ctrl;}
    const void* ObjPtr()const{return obj;}
    const Byte* Obj()const{return static_cast<const Byte*>(obj);}
    const void* Ctrl()const{return ctrl;}
};
namespace objref {bool ExistsHeld(const WeakRef& ref){return ref.Ctrl() && ref.Is(ref.obj);}}
struct Tracking {WeakRef object;bool original=true;};
struct Probe {std::map<const void*,Tracking> rear;} probe;
struct Launch {WeakRef round,shooter;unsigned serial=0,carried=0,epoch=0,lastStep=0,filter=0;sw::BlockKey source{};};
struct Flight {WeakRef shooter;unsigned epoch=0,fired=0,serial=0,step=0;double from[3]{},to[3]{};bool carried=false;};
struct ShiftRound {const Byte* object;int age,life;unsigned mode;};
bool StreamWorldReadFlying(const Byte* object,ShiftRound& out){
    const auto* core=object+kBulletCore;
    out={object,At<int>(core,0xAF8),At<int>(core,0xA08),At<unsigned>(core,0xAF0)};
    return out.age>=0 && out.age<out.life;
}
bool Readable(const void* p,std::size_t){return p!=nullptr;}
const Byte* World(){return islands::pool.world;}
const Byte* Exact(const Byte* world,Id id) {
    const auto index=id&0xFFFFFFu;
    if(world!=World() || !islands::Known(index))return nullptr;
    const auto* b=islands::bodies[index];
    return At<Id>(b,0x50)==id ? b : nullptr;
}
const void* RearBodyOwner(Id id){return reinterpret_cast<const void*(__fastcall*)(Id)>(image+0x108260)(id);}
const Byte* PlayerHuman(){return islands::pool.actor[1];}
bool enabled=true,fault=false;
bool Eligible(){return enabled;}
bool ObjectQueryWindowIdle(){return true;}
DWORD thread=0;
constexpr std::uint64_t session=3;
unsigned originEpoch=0;
sw::Origin origin{};
sw::islands::Directory priorDirectories[2];
std::map<const void*,Launch> launched;
void Log(const char*,...) {}
#include "streamworld_island_exchange.inc"

constexpr unsigned kBulletSystem=0x20B32F0,kSystemSentinel=8,kNodeCore=0x10,kCoreFlags=0xAF4;
SRWLOCK lock=SRWLOCK_INIT;
double NowMs(){return static_cast<double>(GetTickCount64());}
bool Shooter(const ObjRef& who) {
    const auto member=probe.rear.find(who.obj);
    return member!=probe.rear.end() && member->second.original &&
           member->second.object.Ctrl()==who.ctrl && objref::ExistsHeld(member->second.object);
}
#include "streamworld_island_birth.inc"
void BirthChecks(Byte* sample,Byte* sender) {
    auto* core=sample+kBulletCore;
    Byte manager[32]{},head[16]{},link[32]{},mode[16]{};
    const auto priorSystem=At<Byte*>(image,kBulletSystem);
    CHECK(!priorSystem);
    if(priorSystem)return;
    Set<Byte*>(image,kBulletSystem,manager);
    Set<Byte*>(manager,8,head);Set<std::uint64_t>(manager,16,1);
    Set<Byte*>(head,0,link);Set<Byte*>(link,0,head);Set<Byte*>(link,16,core);
    Set<unsigned>(core,0x890,12);Set<unsigned>(core,0xBC0,1);
    Set<int>(core,0xAF8,0);Set<float>(sender,kPosition,1023.5f);
    early::Begin(manager,mode,11);
    CHECK(launched.empty());
    Set<unsigned>(mode,4,1);
    enabled=false;early::Begin(manager,mode,11);enabled=true;
    CHECK(launched.empty());
    Set<Byte*>(core,0x748,sample);
    early::Begin(manager,mode,11);
    CHECK(launched.empty());
    Set<Byte*>(core,0x748,sender);
    early::Begin(manager,mode,11);early::Begin(manager,mode,11);
    CHECK(launched.size()==1 && early::stats.delayed==1);
    Set<int>(core,0xAF8,1);Set<float>(sender,kPosition,1025.f);
    early::Begin(manager,mode,12);
    const auto it=launched.find(sample);
    CHECK(it!=launched.end() && it->second.shooter.Ctrl()==sender && it->second.lastStep==11 &&
          it->second.source.x==0 && !it->second.serial);
    Set<Byte*>(link,0,link);
    early::Begin(manager,mode,13);
    CHECK(early::stats.failed==1);
    early::End();launched.clear();
    Set<Byte*>(image,kBulletSystem,priorSystem);
    Set<int>(core,0xAF8,40);
}
void Run() {
    namespace registry=sw::islands;
    thread=GetCurrentThreadId();
    auto& table=priorDirectories[0];
    auto* const world=islands::pool.world;
    alignas(16) Byte sample[0x1100]{};
    auto* const core=sample+kBulletCore;
    auto* const sender=islands::pool.actor[2];
    auto* const traveler=islands::pool.actor[5];
    Set<const void*>(sample,0x30,sample);
    Set<const void*>(core,0x740,sender);Set<const void*>(core,0x748,sender);
    Set<const void*>(core,0x9A8,sender);Set<const void*>(core,0x9B0,sender);
    Set<float>(core,kCoreDamage,16.f);
    Set<int>(core,0xA08,90);Set<int>(core,0xAF8,40);
    Set<float>(core,0xB90,120.f);
    alignas(16) Byte rider[0x1600]{},seat[kSeatStride]{},untagged[0x1100]{},other[0x1100]{};
    passenger=rider;
    Set<Byte*>(rider,0x30,rider);
    Set<Byte*>(rider,kHumanVehicle,sender);Set<Byte*>(rider,kHumanVehicleCtrl,sender);
    Set<Byte*>(seat,kSeatRider,rider);Set<Byte*>(seat,kSeatRiderCtrl,rider);
    Set<Byte*>(sender,kSeats,seat);Set<std::uint64_t>(sender,kSeatCount,1);
    Set<float>(rider,kHp,167.8f);Set<int>(rider,kTeam,2);
    probe.rear[rider].object=ObjRef::Of(rider);
    Byte* const shells[]={core,untagged+kBulletCore,other+kBulletCore};
    for(auto* extra:{untagged,other}) {
        std::memcpy(extra,sample,sizeof sample);
        Set<Byte*>(extra,0x30,extra);
    }
    for(unsigned field:{0x740u,0x748u,0x9A8u,0x9B0u})Set<const void*>(other+kBulletCore,field,nullptr);
    Set<const void*>(sender,0x30,sender);probe.rear[sender].object=ObjRef::Of(sender);
    BirthChecks(sample,sender);
    auto& born=launched[sample];
    born.serial=25;born.round=ObjRef::Of(sample);
    for(unsigned epoch=1;epoch<=10;++epoch) {
        std::vector<registry::Body> input;
        for(unsigned i=1;i<=islands::kLast;++i) {
            auto* actor=islands::pool.actor[i];
            auto* body=islands::bodies[i];
            const auto id=islands::Identifier(i);
            CHECK(RearBodyOwner(id)==actor);
            const double x=i==2 || i==4 || (i==5 && epoch==2) ? 102405.125 : 5.125;
            Set<double>(islands::moves[i],0x10,x-origin.x);
            islands::Update(i);
            Set<const void*>(actor,0x30,actor);
            Set<float>(actor,kHp,250.f);Set<int>(actor,kTeam,i==2 ? 2 : 1);
            std::memcpy(actor+kPosition,body+0x30,12);
            probe.rear[actor].object=ObjRef::Of(actor);
            registry::Body record{id,i,At<Id>(body,0x80),0,{}};
            record.bounds.Add(x-2.,-2.);record.bounds.Add(x+2.,2.);
            input.push_back(record);
        }
        Set<Byte*>(seat,kSeatRiderCtrl,rider);
        std::memcpy(rider+kPosition,sender+kPosition,12);
        born.shooter=ObjRef::Of(sender);
        std::memcpy(core+0xB80,sender+kPosition,12);
        std::memcpy(core+0xBB0,sender+kPosition,12);
        Set<float>(core,0xBB0,At<float>(core,0xBB0)-2.f);
        registry::Directory proposed;
        CHECK(registry::Build({session,epoch,0},input,table,proposed)==registry::Status::Ready);
        alignas(16) const float by[]={epoch%2 ? -65536.f : 65536.f,0.f,0.f,0.f};
        CHECK(handoff::ExchangeOwned(false,proposed,by,shells,3));
        CHECK(handoff::staged.parts.size()==5 && handoff::staged.flights.size()==3);
        CHECK(handoff::staged.riders==1 && handoff::staged.participants==6 && !handoff::staged.unresolved);
        CHECK(handoff::staged.observed==3 && handoff::staged.currentOnly==1 &&
              handoff::staged.independent==1 && handoff::staged.untagged==2);
        CHECK(epoch==2 || epoch==3 ? table.frame.step==epoch-1 : !table.count);
        ShiftRange(world,by,1,6,1,6);
        for(unsigned i=1;i<=islands::kLast;++i) {
            auto* actor=islands::pool.actor[i];
            Set<float>(actor,kPosition,At<float>(actor,kPosition)+by[0]);
        }
        Set<float>(rider,kPosition,At<float>(rider,kPosition)+by[0]);
        for(auto* moved:shells)
            swshift::MoveRound(reinterpret_cast<float*>(moved+0xB80),reinterpret_cast<float*>(moved+0xBB0),0,by);
        if(epoch==3)Set<float>(traveler,kHp,249.f);
        if(epoch==4)Set<float>(islands::moves[2],0x60,6.f);
        if(epoch==5)Set<float>(core,0xBB0,At<float>(core,0xBB0)+.125f);
        if(epoch==6)Set<const void*>(sender,0x30,traveler);
        if(epoch==7)Set<Id>(islands::bodies[2],0x50,islands::Identifier(2)^0x01000000u);
        if(epoch==8)Set<Byte*>(seat,kSeatRiderCtrl,traveler);
        if(epoch==9)Set<float>(other+kBulletCore,kCoreDamage,17.f);
        if(epoch==10)enabled=false;
        const bool accepted=handoff::ExchangeOwned(true,proposed,by,shells,3);
        CHECK(accepted==(epoch<=2));
        origin.x-=by[0];originEpoch=epoch;
        if(accepted)table=std::move(proposed);else table={};
        Flight observed;
        observed.shooter=born.shooter;observed.carried=born.carried==epoch;
        observed.from[0]=observed.to[0]=102405.125;
        const U ordered[]={islands::Identifier(4),islands::Identifier(2),islands::Identifier(4)};
        CHECK(handoff::Select(observed,world,ordered,3)==accepted);
        if(accepted) {
            CHECK(observed.carried && std::equal(handoff::tickets.begin(),handoff::tickets.end(),ordered));
            auto* joined=untagged+kBulletCore;
            const auto permit=handoff::Admitted(joined,world);
            CHECK(permit && permit->epoch==epoch && permit->ordinal==1 && permit->age==40 && !launched.count(untagged));
            CHECK(!handoff::Admitted(core,world) && !handoff::Admitted(other+kBulletCore,world));
            Set<int>(joined,0xAF8,39);CHECK(!handoff::Admitted(joined,world));Set<int>(joined,0xAF8,40);
            Set<Id>(joined,0x894,33);CHECK(!handoff::Admitted(joined,world));Set<Id>(joined,0x894,0);
            Set<Byte*>(joined,0x9B0,traveler);CHECK(!handoff::Admitted(joined,world));Set<Byte*>(joined,0x9B0,sender);
            Set<float>(joined,kCoreDamage,15.f);CHECK(!handoff::Admitted(joined,world));Set<float>(joined,kCoreDamage,16.f);
            Set<int>(joined,0xAF8,90);handoff::Expire(world);
            CHECK(!handoff::Admitted(joined,world) && handoff::active.admitted.empty());
            Set<int>(joined,0xAF8,40);
            handoff::Used(observed,3);
            observed.shooter=ObjRef::Of(rider);
            CHECK(handoff::Select(observed,world,ordered,3));
            Set<Byte*>(rider,kHumanVehicleCtrl,traveler);
            CHECK(!handoff::Select(observed,world,ordered,3));
            Set<Byte*>(rider,kHumanVehicleCtrl,sender);
            const U mixed[]={ordered[0],islands::Identifier(1)};
            CHECK(!handoff::Select(observed,world,mixed,2));
            const U stale[]={ordered[0]^(1u<<24)};
            CHECK(!handoff::Select(observed,world,stale,1));
        } else CHECK(handoff::active.members.empty());
        if(epoch==7)Set<Id>(islands::bodies[2],0x50,islands::Identifier(2));
    }
    CHECK(handoff::counts.accepted==2 && handoff::counts.declined==8 &&
          handoff::counts.switched==1 && handoff::counts.carried==2);
    handoff::Reset(false);
    CHECK(!handoff::staged.prepared && handoff::active.members.empty() && handoff::tickets.empty());
    launched.clear();probe.rear.clear();passenger=nullptr;Set<Byte*>(sender,kSeats,nullptr);Set<std::uint64_t>(sender,kSeatCount,0);
    std::puts("native shift handoff: 2 committed including a moving owner; HP, velocity, history, control, generation, seat, shot and session conflicts rejected");
}
} // namespace exchangetest
