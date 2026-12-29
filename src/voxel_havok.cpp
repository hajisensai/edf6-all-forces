// Voxel buildings: voxel_collision.h's Port in EDF.dll's own Havok (hknp). What was read, and what the probe measured:
// docs/plan-2026-12-22-voxel-buildings.md §6, §7, §9. Addresses are RVAs of EDF.dll TimeDateStamp 0x678CCB46.
//
// The world: *(image+0x20B2958) is the scene's physics, +0x68 of it the hknpWorld, whose write interface is at +0x18 and whose
// read interface is at +0x20. A body made through the game's own maker (0x11AC750) has a wrapper with a std::shared_ptr's
// control block; the body lives as long as somebody holds that, and here it is the table `made` that does.
//
// Everything here is the game thread's, between the frames' physics steps, but MakeShape (voxel_havok_shape.cpp; the worker under a HavokThread too)
// and Fallen (any). Nothing is called before GamePortReady has compared every function and every interface slot with what was read.
#define NOMINMAX
#include "voxel_collision.h"
#include "voxel_havok_logic.h"
#include "voxel_havok_shape.h"
#include "voxel_stock_look.h"
#include "collision_group_native.h"
#include "edf_layout.h"
#include "map_packs.h"
#include "memory.h"
#include "plugin_log.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <map>
#include <vector>

namespace crew::voxel {
namespace {
using Byte=unsigned char;

constexpr std::size_t kPhysics=0x20B2958,kWorldAt=0x68,kWorldFilter=0x4D8,kWriteIface=0x18,kReadIface=0x20,kWriteTable=0x18BC740,kReadTable=0x18BC9C0;
constexpr unsigned kCreateBody=0x11AC750,kDescCtor=0x11B0780,kDescTransform=0x11B1B30,kDescFilter=0x11B1880;
constexpr unsigned kMaterialDtor=0x9840C0,kCinfoDtor=0xDA0A90;
constexpr unsigned kSetMotionType=0x11B1960,kIsInWorld=0x17E720,kPutIn=0x11B0940,kTakeOut=0x11B1710;
constexpr unsigned kCastRay=0x11A7EE0,kHitReset=0xFDF00,kHitTable=0x1768B78,kBodyObject=0x108260;
constexpr std::uint32_t kRayLayer=0x1B;          // the layer a round's ray asks for buildings with
constexpr unsigned kIsAdded=14,kIsAddedAt=0xDAC150;       // the read interface's: a body the broadphase has (+0x88)
constexpr std::size_t kMotionStride=0x80;

// The write interface's slots that are called, and where each leads.
enum Slot : unsigned { kTransform=17,kVelocity=23,kMass=31,kMassShape=33,kShape=34,kMaterial=36,kProperty=45,kWakeIn=77 };
struct Entry { unsigned slot,at; };
constexpr Entry kSlots[]={{kTransform,0xE51570},{kVelocity,0xE51B60},{kMass,0xE4FF50},{kMassShape,0xE50040},{kShape,0xE51380},
                          {kMaterial,0xE50170},{kProperty,0xDAF270},{kWakeIn,0xDA4FE0},
                          {27,0xE507F0},{35,0xE4F8D0},{47,0xE4F1D0}};       // through the wrappers, or from the ones above

struct Print { unsigned at;unsigned size;Byte bytes[18]; };
constexpr Print kPrints[]={
    {kCreateBody,16,{0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C,0x24,0xB0}},
    {kDescCtor,15,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x4C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20}},
    {kDescTransform,12,{0x0F,0x28,0x42,0x30,0x0F,0x29,0x41,0x40,0x48,0x83,0xC1,0x50}},
    {kDescFilter,4,{0x89,0x51,0x20,0xC3}},
    {kMaterialDtor,15,{0x48,0x83,0xEC,0x28,0x48,0x8B,0x01,0xA8,0x01,0x0F,0x84,0xA1,0x00,0x00,0x00}},
    {kCinfoDtor,16,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x89,0x98,0x00,0x00,0x00}},
    {kSetMotionType,17,{0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x30,0x48,0x8B,0x81,0x00,0x01,0x00,0x00}},
    {kIsInWorld,13,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x81,0x00,0x01,0x00,0x00}},
    {kPutIn,14,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0xD2,0xDD,0xFC,0xFE}},
    {kTakeOut,14,{0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0xE8,0x02,0xD0,0xFC,0xFE}},
    {kCastRay,14,{0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xA0,0x00,0x00,0x00,0x48,0x8B,0x05}},
    {kHitReset,15,{0x33,0xD2,0xB8,0xFF,0xFF,0x00,0x00,0x89,0x51,0x0C,0x0F,0x28,0x05,0x1F,0x4B}},
    {kBodyObject,17,{0x48,0x83,0xEC,0x28,0x48,0x8B,0x05,0xED,0xA6,0xFA,0x01,0x8B,0xD1,0x48,0x8D,0x48,0x10}},
    {kIsAddedAt,12,{0x8B,0xC2,0x25,0xFF,0xFF,0xFF,0x00,0x3D,0xFF,0xFF,0xFF,0x00}},
    {0xE51570,14,{0x4C,0x8B,0xDC,0x53,0x56,0x57,0x41,0x55,0x41,0x56,0x48,0x83,0xEC,0x60}},
    {0xE51B60,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18}},
    {0xE4FF50,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18}},
    {0xE50040,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18}},
    {0xE50170,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x6C,0x24,0x10,0x48,0x89,0x74,0x24,0x18}},
    {0xE51380,12,{0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x56,0x57}},
    {0xDAF270,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30}},
    {0xDA4FE0,15,{0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7C,0x24,0x18}},
    {0xE507F0,15,{0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x48,0x89,0x7C,0x24,0x20}},
    {0xE4F8D0,15,{0x4C,0x8B,0xDC,0x49,0x89,0x5B,0x08,0x49,0x89,0x6B,0x10,0x49,0x89,0x73,0x18}},
    {0xE4F1D0,15,{0x40,0x55,0x53,0x56,0x57,0x41,0x55,0x48,0x8D,0xAC,0x24,0x60,0xF8,0xFF,0xFF}},
};

template<class F> F Fn(unsigned rva) noexcept { return reinterpret_cast<F>(image+rva); }
template<class F> F Virtual(const void* object,std::size_t slot) noexcept { return reinterpret_cast<F>(At<void**>(object,0)[slot]); }

// ---- The world ----
Byte* Physics() noexcept { return At<Byte*>(image,kPhysics); }
Byte* World() noexcept { Byte* const g=Physics();return g!=nullptr ? At<Byte*>(g,kWorldAt) : nullptr; }
Byte* Writer(Byte* world) noexcept { return world+kWriteIface; }
using stock::BodyOf;
const Byte* MotionOf(const Byte* world,const Byte* body) noexcept {
    return At<const Byte*>(world,0x178)+std::size_t{At<std::uint32_t>(body,0x80)}*kMotionStride;
}
Pose PoseOf(const Byte* body) noexcept {
    Pose out;
    float columns[3][4];
    std::memcpy(columns,body,sizeof columns);
    havok::FromColumns(columns,out.rotation);
    for(int a=0;a<3;++a)out.position[a]=At<float>(body,0x30+4*static_cast<std::size_t>(a))+At<float>(body,0x40+4*static_cast<std::size_t>(a));
    return out;
}

void DropControl(void* ctrl) noexcept {         // a std::_Ref_count_base's strong reference
    if(ctrl==nullptr)return;
    auto* const uses=reinterpret_cast<volatile long*>(static_cast<Byte*>(ctrl)+8);
    if(_InterlockedDecrement(uses)!=0)return;
    Virtual<void(__fastcall*)(void*)>(ctrl,0)(ctrl);
    if(_InterlockedDecrement(uses+1)==0)Virtual<void(__fastcall*)(void*)>(ctrl,1)(ctrl);
}

// ---- The port ----
class HavokPort final : public Port {
public:
    ShapeHandle MakeShape(const std::vector<Block>& boxes) noexcept override {
        const char* refused=nullptr;
        void* const shape=shapes_.Make(boxes,&refused);
        if(refused!=nullptr)Refuse(refused,0);
        return {shape};
    }
    void Release(ShapeHandle shape) noexcept override { havok::Release(shape.shape); }

    BodyHandle MakeStatic(ShapeHandle shape,const Pose& pose,const BodyLook& look) noexcept override {
        return Make(shape,pose,Kind::fixed,look.filter,look,false);
    }
    // At rest: the game's maker gives it no velocity, and none is set.
    BodyHandle MakeDynamic(ShapeHandle shape,const Pose& pose,const Mass& mass,const BodyLook& look,bool keyframed) noexcept override {
        const BodyHandle body=Make(shape,pose,keyframed ? Kind::keyframed : Kind::dynamic,FallenFilter(Fall::moving),look,true);
        if(Valid(body))SetMass(body,mass);
        return body;
    }
    bool SetShape(BodyHandle body,ShapeHandle shape) noexcept override {
        if(!Valid(shape) || There(body)==nullptr)return false;
        Byte* const w=Writer(World());
        Virtual<void(__fastcall*)(void*,std::uint32_t,void*,int)>(w,kShape)(w,body.id,shape.shape,0);
        return true;
    }
    void Destroy(BodyHandle body) noexcept override {
        const auto it=made_.find(body.id);
        if(it==made_.end())return;
        // With its world the body went as well; its wrapper would ask that world to take it out. What is lost is the wrapper.
        if(it->second.world==World())DropControl(it->second.ctrl);
        else Log("VOXEL havok: body %06X outlived its world",body.id&0xFFFFFFu);
        AcquireSRWLockExclusive(&lock_);
        made_.erase(it);
        ReleaseSRWLockExclusive(&lock_);
    }
    bool Read(BodyHandle body,Pose* pose,Motion* motion) noexcept override {
        const Byte* const b=There(body);
        if(b==nullptr)return false;
        *pose=PoseOf(b);
        *motion={};
        if(!havok::Sound(*pose)){Refuse("the place Havok has",body.id);return false;}
        if(At<std::uint32_t>(b,0x80)==0)return true;                // a static one: all share the world's first motion
        const Byte* const m=MotionOf(World(),b);
        float turn[4],spin[3];
        std::memcpy(turn,m,sizeof turn);
        std::memcpy(motion->linear,m+0x60,sizeof motion->linear);
        std::memcpy(spin,m+0x70,sizeof spin);
        havok::Turned(turn,spin,motion->angular);                   // kept about the motion's own axes
        return true;
    }
    void SetMotion(BodyHandle body,const Motion& motion) noexcept override {
        const Byte* const b=There(body);
        if(b==nullptr || At<std::uint32_t>(b,0x80)==0)return;
        if(!havok::Sound(motion)){Refuse("a speed",body.id);return;}
        alignas(16) const float linear[4]={motion.linear[0],motion.linear[1],motion.linear[2],0};
        alignas(16) const float angular[4]={motion.angular[0],motion.angular[1],motion.angular[2],0};
        Byte* const w=Writer(World());
        Virtual<void(__fastcall*)(void*,std::uint32_t,const float*,const float*,int)>(w,kVelocity)(w,body.id,linear,angular,0);
    }
    void SetMass(BodyHandle body,const Mass& mass) noexcept override {
        if(There(body)==nullptr)return;
        if(!havok::Sound(mass)){Refuse("a mass",body.id);return;}
        const havok::Principal p=havok::PrincipalOf(mass.inertia);
        // hkMassDistribution: the centre, a volume, the principal axes, the inertia of one kilogram about them.
        alignas(16) float given[12]={};
        for(int a=0;a<3;++a) {
            given[a]=static_cast<float>(mass.centre[a]);
            given[8+a]=static_cast<float>(p.moment[a]/mass.kg);
        }
        given[3]=static_cast<float>(mass.kg/2400);
        std::memcpy(given+4,p.rotation,sizeof p.rotation);
        Byte* const w=Writer(World());
        Virtual<void(__fastcall*)(void*,std::uint32_t,const float*,int)>(w,kMassShape)(w,body.id,given,2);      // 2: the next call works it out
        Virtual<void(__fastcall*)(void*,std::uint32_t,float,int)>(w,kMass)(w,body.id,static_cast<float>(mass.kg),0);
    }
    void Freeze(BodyHandle body,const Pose& at) noexcept override {
        const auto it=made_.find(body.id);
        if(it==made_.end() || There(body)==nullptr)return;
        if(!havok::Sound(at)){Refuse("a resting place",body.id);return;}
        SetMotion(body,{});
        alignas(16) float columns[3][4];
        havok::Columns(at.rotation,columns);
        alignas(16) const double place[4]={at.position[0],at.position[1],at.position[2],1};
        Byte* const w=Writer(World());
        Virtual<void(__fastcall*)(void*,std::uint32_t,const float*,const double*,int)>(w,kTransform)(w,body.id,columns[0],place,0);
        Fn<void(__fastcall*)(void*,int)>(kSetMotionType)(it->second.wrapper,static_cast<int>(Kind::fixed));
    }
    void Harden(BodyHandle body) noexcept override {
        const auto it=made_.find(body.id);
        if(it==made_.end() || There(body)==nullptr)return;
        collisiongroup::SetInfo(it->second.wrapper,FallenFilter(Fall::hard));
    }
    bool Fallen(BodyHandle body) const noexcept override {
        AcquireSRWLockShared(&lock_);
        const auto it=made_.find(body.id);
        const bool fell=it!=made_.end() && it->second.fell;
        ReleaseSRWLockShared(&lock_);
        return fell;
    }
    void Keyframe(BodyHandle body,const Pose& target,float seconds) noexcept override {
        const Byte* const b=There(body);
        if(b==nullptr || !(seconds>0) || At<std::uint32_t>(b,0x80)==0)return;
        // The centre as Havok has it: the velocity is that point's.
        const Pose now=PoseOf(b);
        const Byte* const m=MotionOf(World(),b);
        const float back[4]={-now.rotation[0],-now.rotation[1],-now.rotation[2],now.rotation[3]};
        float apart[3],centre[3];
        for(int a=0;a<3;++a)apart[a]=static_cast<float>(At<double>(m,0x10+8*static_cast<std::size_t>(a))-now.position[a]);
        havok::Turned(back,apart,centre);
        SetMotion(body,havok::Towards(now,target,centre,seconds));
    }
    bool ShowStock(const BodyLook& look,bool shown) noexcept override {
        void* const owner=look.owner;
        try {
            Byte* const world=World();
            const auto taken=stock_.find(owner);
            if(shown && taken==stock_.end())return false;
            std::vector<Byte*> bodies;
            std::string why,odd,gone;
            if(!stock::Bodies(owner,look.parts.get(),world,&bodies,&why,&odd)) {
                Say(owner,"its own collision is not to be read: ",why);
                return false;                   // what was taken off is still known: the next try may read it
            }
            const stock::Calls game=Game();
            if(shown) {
                const bool back=stock::PutBack(bodies,taken->second,game,&why,&gone);
                if(!gone.empty())Say(owner,"bodies that went while they were off:",gone+(odd.empty() ? "" : "; left out:"+odd));
                if(!back){Say(owner,"",why);return false;}
                stock_.erase(taken);
                return true;
            }
            // An object that went without its own being put back leaves its ids; another may have its address now, and all of its bodies in.
            if(taken!=stock_.end() && std::any_of(bodies.begin(),bodies.end(),[&](const Byte* b) {
                return std::binary_search(taken->second.begin(),taken->second.end(),stock::IdOf(b)) && !game.in(b);
            }))return false;
            if(!odd.empty())Say(owner,"bodies left where they are:",odd);
            std::vector<std::uint32_t>& ids=stock_[owner];
            ids.clear();ids.reserve(bodies.size());
            if(stock::TakeOff(bodies,game,&ids,&why))return true;
            stock_.erase(owner);
            Say(owner,"",why);
            return false;
        } catch(...) { return false; }
    }
    bool Stock(const BodyLook& look,std::vector<StockBody>* out) noexcept override {
        void* const owner=look.owner;
        try {
            out->clear();
            Byte* const world=World();
            std::vector<Byte*> bodies;
            std::string why;
            if(!stock::Bodies(owner,look.parts.get(),world,&bodies,&why)){Say(owner,"its own collision is not to be read: ",why);return false;}
            const stock::Calls game=Game();
            void* const read=world+kReadIface;
            for(const Byte* const b:bodies) {
                const std::uint32_t id=stock::IdOf(b);
                out->push_back({id,At<std::uint32_t>(BodyOf(world,id),stock::kBodyFilter),game.in(b),
                                Virtual<int(__fastcall*)(void*,std::uint32_t)>(read,kIsAdded)(read,id)!=0});
            }
            return true;
        } catch(...) { return false; }
    }
    bool Ray(const float from[3],const float to[3],RayMet* out) noexcept override {
        struct alignas(16) Input { float from[4],to[4];std::uint32_t filter,zero;std::uint64_t rest; };
        if(World()==nullptr || !Finite(from,3) || !Finite(to,3))return false;
        const Input in{{from[0],from[1],from[2],1},{to[0],to[1],to[2],1},kRayLayer,0,0};
        alignas(16) Byte hit[0xA0]{};
        Put(hit,0,static_cast<const void*>(image+kHitTable));
        Fn<void(__fastcall*)(void*)>(kHitReset)(hit);
        Fn<void(__fastcall*)(void*,void*,const Input*)>(kCastRay)(Physics()+0x10,hit,&in);
        if(At<std::int32_t>(hit,0x0C)==0)return false;
        out->body=At<std::uint32_t>(hit,0x78);
        std::memcpy(out->point,hit+0x30,sizeof out->point);
        out->owner=Fn<void*(__fastcall*)(std::uint32_t)>(kBodyObject)(out->body);
        return true;
    }
    void SetOwner(BodyHandle body,void* owner) noexcept override {
        if(There(body)!=nullptr)Own(Writer(World()),body.id,owner);
    }
    void WakeNear(const float low[3],const float high[3]) noexcept override {
        Byte* const world=World();
        if(world==nullptr)return;
        if(!Finite(low,3) || !Finite(high,3)){Refuse("a volume to wake",0);return;}
        alignas(16) const float box[8]={low[0],low[1],low[2],0,high[0],high[1],high[2],0};
        Byte* const w=Writer(world);
        Virtual<void(__fastcall*)(void*,const float*,std::uint32_t)>(w,kWakeIn)(w,box,0xFFFFFFFFu);
    }

private:
    enum class Kind : int { fixed=0, keyframed=1, dynamic=2 };
    struct Made { Byte* wrapper=nullptr;void* ctrl=nullptr;const Byte* world=nullptr;bool fell=false; };
    havok::Shapes shapes_;
    std::map<std::uint32_t,Made> made_;         // written by the game thread alone, under the lock for Fallen's sake
    mutable SRWLOCK lock_=SRWLOCK_INIT;
    std::map<void*,std::vector<std::uint32_t>> stock_;      // by building: the bodies that were in the world when they were taken off

    static void Own(Byte* w,std::uint32_t body,void* owner) noexcept {
        Virtual<void(__fastcall*)(void*,std::uint32_t,std::uint32_t,const void*,std::size_t)>(w,kProperty)(w,body,0,&owner,sizeof owner);
    }
    const Byte* There(BodyHandle body) const noexcept {
        const auto it=made_.find(body.id);
        Byte* const world=World();
        return it!=made_.end() && it->second.world==world ? BodyOf(world,body.id) : nullptr;
    }
    static stock::Calls Game() noexcept {
        return {Fn<bool(__fastcall*)(const void*)>(kIsInWorld),Fn<void(__fastcall*)(void*)>(kPutIn),Fn<void(__fastcall*)(void*)>(kTakeOut)};
    }
    // Asked for again every tick while it does not work: not a line for each.
    static void Say(const void* owner,const char* what,const std::string& why) noexcept {
        static unsigned count=0;
        if(WorthALine(++count))Log("VOXEL havok: %p: %s%.700s (no. %u)",owner,what,why.c_str(),count);
    }
    // A number that is none never gets to Havok (finite.h). Any thread: MakeShape is the worker's.
    static void Refuse(const char* what,std::uint32_t id) noexcept {
        static std::atomic<unsigned> count{0};
        const unsigned n=count.fetch_add(1)+1;
        if(WorthALine(n))Log("VOXEL havok: refused %s that is not finite (body %06X, no. %u)",what,id&0xFFFFFFu,n);
    }
    // As the game makes one of its own (0x4CD930).
    BodyHandle Make(ShapeHandle shape,const Pose& pose,Kind kind,std::uint32_t filter,const BodyLook& look,bool fell) noexcept {
        Byte* const world=World();
        if(!Valid(shape) || world==nullptr)return {};
        if(!havok::Sound(pose)){Refuse("a place",0);return {};}
        alignas(16) Byte desc[0x1C0]{};
        Fn<void(__fastcall*)(void*)>(kDescCtor)(desc);
        desc[0x38]=static_cast<Byte>(kind);
        if(kind==Kind::keyframed)desc[0x26]=1;
        for(const std::size_t at:{std::size_t{0x10},std::size_t{0x1A0}}) {
            havok::AddRef(shape.shape);
            void* const old=At<void*>(desc,at);
            Put(desc,at,shape.shape);
            havok::Release(old);
        }
        alignas(16) float matrix[4][4];
        havok::Columns(pose.rotation,matrix);
        for(int a=0;a<3;++a)matrix[3][a]=pose.position[a];
        matrix[3][3]=1;
        Fn<void(__fastcall*)(void*,const float*)>(kDescTransform)(desc,matrix[0]);
        Fn<void(__fastcall*)(void*,std::uint32_t)>(kDescFilter)(desc,filter);
        void* out[2]={};
        Fn<void*(__fastcall*)(void*,void**,void*)>(kCreateBody)(Physics()+0x10,out,desc);
        havok::Release(At<void*>(desc,0x1A0));
        DropControl(At<void*>(desc,0x198));
        DropControl(At<void*>(desc,0x188));
        havok::Release(At<void*>(desc,0xC8));
        Fn<void(__fastcall*)(void*)>(kMaterialDtor)(desc+0xC0);
        Fn<void(__fastcall*)(void*)>(kCinfoDtor)(desc+0x10);
        if(out[0]==nullptr)return {};
        const BodyHandle body{At<std::uint32_t>(out[0],0xF0)};
        bool kept=false;
        AcquireSRWLockExclusive(&lock_);
        try { kept=made_.emplace(body.id,Made{static_cast<Byte*>(out[0]),out[1],world,fell}).second; } catch(...) {}
        ReleaseSRWLockExclusive(&lock_);
        if(!kept || !Valid(body)) {     // an id still in the table is a body somebody forgot to Destroy with its world
            Log("VOXEL havok: body %06X refused: its id is still held",body.id&0xFFFFFFu);
            DropControl(out[1]);
            return {};
        }
        Byte* const w=Writer(world);
        // The length is read as 64 bits (0xDAF270): an int there leaves its upper half to chance, and the copy runs wild.
        Own(w,body.id,look.owner);
        Virtual<void(__fastcall*)(void*,std::uint32_t,std::uint16_t,int,int)>(w,kMaterial)(w,body.id,look.material,0,0);
        return body;
    }
};
}  // namespace

bool GamePortReady() noexcept {
    static int state=0;                         // 1 ready, 2 refused
    if(state!=0)return state==1;
    state=2;
    if(!havok::ShapesMatch())return false;
    for(const Print& p:kPrints)if(!Matches(p.at,p.bytes,p.size)) {
        Log("VOXEL havok: EDF+%X is not what was read: voxel collision off",p.at);
        return false;
    }
    for(const Entry& e:kSlots)if(At<const Byte*>(image,kWriteTable+8*std::size_t{e.slot})!=image+e.at) {
        Log("VOXEL havok: write interface slot %u does not lead to EDF+%X: voxel collision off",e.slot,e.at);
        return false;
    }
    if(At<const Byte*>(image,kReadTable+8*std::size_t{kIsAdded})!=image+kIsAddedAt || At<const Byte*>(image,kHitTable+16)!=image+kHitReset) {
        Log("VOXEL havok: the read interface or the ray's collector is not what was read: voxel collision off");
        return false;
    }
    if(!collisiongroup::NativeMatches() || !mappacks::RouterPrintsOk()) {
        Log("VOXEL havok: the collision groups or the memory router are not what was read: voxel collision off");
        return false;
    }
    Log("VOXEL havok: ready (%zu functions, %zu slots)",std::size(kPrints),std::size(kSlots));
    state=1;
    return true;
}
Port& GamePort() noexcept {
    // Never torn down: at exit the game's world may be gone before the plugin's statics.
    static HavokPort& port=*new HavokPort;
    return port;
}

void SayWorldFilter() noexcept {
    static const Byte* toldWorld=nullptr;
    static const void* toldFilter=nullptr;
    const Byte* const world=World();
    if(world==nullptr){toldWorld=nullptr;return;}
    const void* const has=At<const void*>(world,kWorldFilter);
    if(toldWorld==world && toldFilter==has)return;
    toldWorld=world;toldFilter=has;
    const void* const game=collisiongroup::Filter();
    Log("VOXEL havok: world filter=%d%s",has!=nullptr && has==game ? 1 : 0,has==nullptr ? ": it has none, no layer or group counts" : has!=game ? ": not the game's" : "");
}

bool StockLook(void* owner,const std::shared_ptr<const StockParts>& parts,BodyLook* out,std::string* why) noexcept {
    try { return stock::Look(owner,parts,World(),out,why); } catch(...) { return false; }
}

HavokThread::HavokThread() noexcept { static_assert(sizeof router_==mappacks::kRouterSize);up_=mappacks::RouterUp(router_); }
HavokThread::~HavokThread() { if(up_)mappacks::RouterDown(router_); }

}  // namespace crew::voxel
