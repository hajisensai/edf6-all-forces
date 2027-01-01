#include "mission_crew.h"
#include "aircraft_class.h"
#include "layout.h"
#include "combined_arms.h"
#include "real_driver_native.h"
#include "objref.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "core.h"
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "memory.h"
#include "online_authority.h"
#include <cstring>

namespace crew {
namespace {
constexpr unsigned kStockRide=0x633030,kProteusRide=0x6490C0;
constexpr std::size_t kRideSlot=50;
constexpr unsigned char kRideSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x56,0x48,0x8D};
using RideFn=void(__fastcall*)(void*,bool);
struct Hooked { unsigned vtable; RideFn original; };
Hooked hooks[64]{};std::size_t hookCount=0;
bool installed=false;
MissionCrewFactoryFn factory=nullptr;MissionVehicleIdFn readId=nullptr;MissionCrewTickFn tick=nullptr;
struct Entry { ObjRef vehicle; bool requested,dispatched,restored,spawned,prepared,prepareAttempted; };
Entry entries[256]{};

Entry* Observe(unsigned char* v) noexcept {
    // Hits never need a free slot. Probe liveness only on insertion,
    // after looking for the exact object/control pair in the whole table.
    for(auto& e:entries)if(e.vehicle.Is(v))return &e;
    for(auto& e:entries) {
        if(e.vehicle && Readable(e.vehicle.obj,kSelfCtrl+8) && e.vehicle.Is(e.vehicle.obj))continue;
        e=Entry{};e.vehicle=ObjRef::Of(v);return &e;
    }
    return nullptr;
}

bool PrepareIntent(Entry& e,unsigned char* v) noexcept {
    if(e.prepared)return true;
    // Installation can finish after a script's one-shot RideAi call. Preserve that intent until
    // the native adapter is ready, but never retry a native setup fault on every vehicle frame.
    if(e.prepareAttempted || !RealDriverNativeReady())return false;
    e.prepareAttempted=true;
    e.prepared=PrepareNpcVehicle(v,e.spawned);
    if(e.prepared)Put<int>(v,0xE30,1);
    else Log("MISSION CREW v=%p: native AI intent retained, vehicle setup failed",v);
    return e.prepared;
}

void RequestRide(unsigned char* v,bool spawned) noexcept {
    Entry* e=Observe(v);
    if(!e)return;
    // Source of truth: an actual native RideAi invocation, not the vehicle's location, route,
    // model or team. Ordinary player calls / map objects with no AI request never set this.
    e->restored=e->requested || e->dispatched;
    e->requested=true;e->dispatched=false;e->spawned=spawned;
    e->prepared=false;e->prepareAttempted=false;
    EnsureInputs();
    PrepareIntent(*e,v);
}

void __fastcall RideHook(void* object,bool spawned) noexcept {
    auto* v=static_cast<unsigned char*>(object);
    if(!Cfg().enabled) {
        const void* table=At<const void*>(v,0);
        for(std::size_t i=0;i<hookCount;++i)if(table==image+hooks[i].vtable) {
            hooks[i].original(v,spawned);return;
        }
        return;
    }
    if(installed)RequestRide(v,spawned);
}
}

#if defined(EDF6VehicleCrew_EXPORTS) || defined(EDF6_TEST_AIRCRAFT_CLASS)
void __fastcall aircraft::FixedWingRide(void* v,bool spawned) noexcept {
    if(!installed || !CrewInstalled() || !Cfg().enabled) {
        reinterpret_cast<RideFn>(image+kStockRide)(v,spawned);
        return;
    }
    RequestRide(static_cast<unsigned char*>(v),spawned);
}
#endif

void ConfigureMissionCrew(MissionCrewFactoryFn f,MissionVehicleIdFn ids,MissionCrewTickFn step) noexcept {factory=f;readId=ids;tick=step;}
bool RequestCampaignCrew(unsigned char* v) noexcept {
    if(!installed || !v || !OnlineMaySeatNpc(v))return false;
    RequestRide(v,true);
    const auto* entry=Observe(v);
    return entry && entry->requested;
}
void RetryMissionCrew(unsigned char* v) noexcept {if(Entry* e=Observe(v))e->dispatched=false;}

bool InstallMissionCrewHooks(const unsigned* tables,std::size_t count) noexcept {
    if(installed)return true;
    if(!tables || count==0 || count>64 || !Matches(kStockRide,kRideSig,sizeof(kRideSig)))return false;
    // Check the complete set before any mutation. Proteus creates extra Dummies inside its own
    // wrapper, so patch that wrapper too rather than just its call to the common implementation.
    for(std::size_t i=0;i<count;++i) {
        auto* slot=reinterpret_cast<void**>(image+tables[i])+kRideSlot;
        if(!Readable(slot,8) || (*slot!=image+kStockRide && *slot!=image+kProteusRide))return false;
    }
    for(std::size_t i=0;i<count;++i) {
        auto* slot=reinterpret_cast<void**>(image+tables[i])+kRideSlot;
        void* old=*slot;hooks[i]={tables[i],reinterpret_cast<RideFn>(old)};
        if(!PatchVtableSlot(slot,old,reinterpret_cast<void*>(&RideHook))) {
            for(std::size_t j=0;j<i;++j)PatchVtableSlot(reinterpret_cast<void**>(image+hooks[j].vtable)+kRideSlot,
                reinterpret_cast<void*>(&RideHook),reinterpret_cast<void*>(hooks[j].original));
            hookCount=0;return false;
        }
        hookCount=i+1;
    }
    installed=true;Log("MISSION CREW %zu stock RideAi slots replaced by real-crew deployment",count);return true;
}

void MissionCrewVehicleFrame(unsigned char* v) noexcept {
    if(!installed || !Cfg().enabled || !v || v[kDead])return;
    Entry* e=Observe(v);if(!e)return;
    if(CombinedArmsHoldsKeys())return;   // leave the request pending until deployment
    if(tick)tick(v);
    if(e->dispatched)return;
    // Handles a mission already running when the plugin initialized, without disturbing its route.
    bool legacy=false;
    for(unsigned i=0;i<SeatCount(v);++i)legacy=legacy || SeatRider(SeatAt(v,i))==Rider::dummy;
    if(legacy)e->requested=true;
    if(!e->requested || !PrepareIntent(*e,v))return;
    if(!legacy && NpcDriver(v)){e->dispatched=true;return;}
    if(factory && OnlineMaySeatNpc(v))e->dispatched=factory(v,e->restored);
}

bool MissionAiVehicle(const unsigned char* v) noexcept {
    if(!v || !Readable(v,kSelfCtrl+8))return false;
    // A Dummy at the wheel is the stock RideAi's own rider (the plugin never makes one: npcai.cpp NpcInSeat).
    if(SeatCount(v)>0 && SeatRider(SeatAt(const_cast<unsigned char*>(v),0))==Rider::dummy)return true;
    for(const auto& e:entries)if(e.vehicle.Is(v))return e.requested;
    return false;
}

unsigned char* MissionVehicleById(const unsigned char* id) noexcept {
    if(!id || !readId)return nullptr;
    for(const auto& e:entries) {
        auto* v=static_cast<unsigned char*>(const_cast<void*>(e.vehicle.obj));
        if(!v || !Readable(v,kSelfCtrl+8) || !e.vehicle.Is(v) || v[kDead])continue;
        unsigned char current[32]{};
        if(readId(v,current) && std::memcmp(current,id,32)==0)return v;
    }
    return nullptr;
}

void ReleaseLegacyMissionRiders(unsigned char* v) noexcept {
    if(!v || !OnlineMaySeatNpc(v))return;
    for(unsigned i=0;i<SeatCount(v);++i) {
        auto* seat=SeatAt(v,i);
        if(SeatRider(seat)==Rider::dummy)reinterpret_cast<void(__fastcall*)(void*,void*)>(image+kSeatKick)(v,seat);
    }
}
void ResetMissionCrew() noexcept {for(auto& e:entries)e=Entry{};}
}
