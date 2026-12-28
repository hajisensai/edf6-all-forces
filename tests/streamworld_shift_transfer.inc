// Private holder, empty application entry point. The native property
// lookup and E84620 body/motion/previous-box move are real. We supply
// the game root, control and projectile records for the same exchange
// module compiled into the plug-in. No process or live memory is used.
namespace exchangetest {
namespace sw=crew::streamworld;
using Id=std::uint32_t;
constexpr unsigned kPosition=0x90,kHp=0x2F8,kTeam=0x314,kBulletCore=0x140,kCoreDamage=0x780;
constexpr unsigned kMostBodies=1u<<20,kBodyShape=0x78;
template<class T>T At(const Byte* p,std::size_t off) {
    T v;std::memcpy(&v,p+off,sizeof v);return v;
}
template<class T>void Set(Byte* p,std::size_t off,T v){std::memcpy(p+off,&v,sizeof v);}
struct ObjRef {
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
struct Launch {WeakRef round,shooter;unsigned serial=0,carried=0;};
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
    Byte* const shells[]={core};
    auto& born=launched[sample];
    born.serial=25;born.round=ObjRef::Of(sample);
    for(unsigned epoch=1;epoch<=8;++epoch) {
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
        born.shooter=ObjRef::Of(sender);
        std::memcpy(core+0xB80,sender+kPosition,12);
        std::memcpy(core+0xBB0,sender+kPosition,12);
        Set<float>(core,0xBB0,At<float>(core,0xBB0)-2.f);
        registry::Directory proposed;
        CHECK(registry::Build({session,epoch,0},input,table,proposed)==registry::Status::Ready);
        alignas(16) const float by[]={epoch%2 ? -65536.f : 65536.f,0.f,0.f,0.f};
        CHECK(handoff::ExchangeOwned(false,proposed,by,shells,1));
        CHECK(handoff::staged.parts.size()==5 && handoff::staged.flights.size()==1);
        CHECK(epoch==2 || epoch==3 ? table.frame.step==epoch-1 : !table.count);
        ShiftRange(world,by,1,6,1,6);
        for(unsigned i=1;i<=islands::kLast;++i) {
            auto* actor=islands::pool.actor[i];
            Set<float>(actor,kPosition,At<float>(actor,kPosition)+by[0]);
        }
        swshift::MoveRound(reinterpret_cast<float*>(core+0xB80),reinterpret_cast<float*>(core+0xBB0),0,by);
        if(epoch==3)Set<float>(traveler,kHp,249.f);
        if(epoch==4)Set<float>(islands::moves[2],0x60,6.f);
        if(epoch==5)Set<float>(core,0xBB0,At<float>(core,0xBB0)+.125f);
        if(epoch==6)Set<const void*>(sender,0x30,traveler);
        if(epoch==7)Set<Id>(islands::bodies[2],0x50,islands::Identifier(2)^0x01000000u);
        if(epoch==8)enabled=false;
        const bool accepted=handoff::ExchangeOwned(true,proposed,by,shells,1);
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
            handoff::Used(observed,3);
            const U mixed[]={ordered[0],islands::Identifier(1)};
            CHECK(!handoff::Select(observed,world,mixed,2));
            const U stale[]={ordered[0]^(1u<<24)};
            CHECK(!handoff::Select(observed,world,stale,1));
        } else CHECK(handoff::active.members.empty());
        if(epoch==7)Set<Id>(islands::bodies[2],0x50,islands::Identifier(2));
    }
    CHECK(handoff::counts.accepted==2 && handoff::counts.declined==6 &&
          handoff::counts.switched==1 && handoff::counts.carried==2);
    handoff::Reset(false);
    CHECK(!handoff::staged.prepared && handoff::active.members.empty() && handoff::tickets.empty());
    launched.clear();probe.rear.clear();
    std::puts("native shift handoff: 2 committed including a moving owner; HP, velocity, history, control, generation and session conflicts rejected");
}
} // namespace exchangetest
