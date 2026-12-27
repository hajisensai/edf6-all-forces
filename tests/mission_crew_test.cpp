#define EDF6_TEST_AIRCRAFT_CLASS
#include "../src/mission_crew.cpp"
#include <cstdio>
#include <cstdlib>
namespace crew {
unsigned char* image=nullptr;Config config{};
const Config& Cfg() noexcept {return config;}
void Log(const char*,...) noexcept {}
void EnsureInputs() noexcept {}
bool crewReady=false;
bool CrewInstalled() noexcept {return crewReady;}
bool nativeReady=true,setupWorks=true;int preparations=0;
bool RealDriverNativeReady() noexcept {return nativeReady;}
bool PrepareNpcVehicle(unsigned char*,bool) noexcept {++preparations;return setupWorks;}
bool deploying=false;
bool CombinedArmsHoldsKeys() noexcept {return deploying;}
bool alreadyCrewed=false;
bool NpcDriver(const unsigned char*) noexcept {return alreadyCrewed;}
bool canSeat=true;
bool OnlineMaySeatNpc(const void*) noexcept {return canSeat;}
}
namespace {
int requests=0,checks=0;
bool Factory(unsigned char*,bool) noexcept {++requests;return true;}
bool Id(const unsigned char* v,unsigned char* out) noexcept {std::memset(out,0,32);std::memcpy(out,&v,sizeof(v));return true;}
void Check(bool b,const char* why){++checks;if(!b){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
void* stockVehicle=nullptr;int stockRides=0;
void __fastcall StockRide(void* v,bool spawned) {
    Check(v==stockVehicle && spawned==(stockRides==0),"inactive wing calls the stock ride with unchanged arguments");
    ++stockRides;
}
}
int main() {
 using namespace crew;
 image=static_cast<unsigned char*>(VirtualAlloc(nullptr,0x1800000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
 Check(image!=nullptr,"private native image");
 unsigned tables[2]={0x1000,0x2000};
 Put<void*>(image+tables[0],50*8,image+kStockRide);Put<void*>(image+tables[1],50*8,image+kProteusRide);
 std::memcpy(image+kStockRide,kRideSig,sizeof(kRideSig));
 Check(InstallMissionCrewHooks(tables,2),"both stock and Proteus slots intercepted");
 Check(At<void*>(image+tables[0],50*8)==reinterpret_cast<void*>(&RideHook) &&
       At<void*>(image+tables[1],50*8)==reinterpret_cast<void*>(&RideHook),"Proteus cannot create extra Dummy seats");
 unsigned char vehicle[0xE40]{},ctrl[16]{};
 Put<void*>(vehicle,0,image+tables[0]);Put<void*>(vehicle,kSelfCtrl,ctrl);Put<int>(ctrl,8,1);
 auto call=reinterpret_cast<RideFn>(At<void*>(image+tables[0],50*8));
 call(vehicle,true);
 Check(At<int>(vehicle,0xE30)==1 && entries[0].requested,"script creation retains intercepted snapshot origin");
 MissionCrewVehicleFrame(vehicle);Check(requests==0,"unready support waits without manufacturing a rider");
 ConfigureMissionCrew(&Factory,&Id);
 deploying=true;MissionCrewVehicleFrame(vehicle);
 Check(!requests && entries[0].requested && !entries[0].dispatched,"no boarding during deployment");
 deploying=false;MissionCrewVehicleFrame(vehicle);
 Check(requests==1 && entries[0].dispatched,"unified support factory dispatches script crew once");
 MissionCrewVehicleFrame(vehicle);Check(requests==1,"frame updates do not duplicate deployment");
 unsigned char id[32]{};Id(vehicle,id);Check(MissionVehicleById(id)==vehicle,"existing vehicle resolved by canonical ID");
 call(vehicle,false);MissionCrewVehicleFrame(vehicle);
 Check(requests==2 && entries[0].restored,"snapshot restore reuses real-crew request hook");
 vehicle[kDead]=1;Check(MissionVehicleById(id)==nullptr,"dead vehicle cannot receive network crew");vehicle[kDead]=0;
 ResetMissionCrew();Check(MissionVehicleById(id)==nullptr,"mission reset discards prior vehicle identities");
 // Merely observing an empty vehicle (ordinary player call or no-AI map placement) is not AI intent.
 requests=0;preparations=0;ConfigureMissionCrew(&Factory,&Id);MissionCrewVehicleFrame(vehicle);
 Check(requests==0 && preparations==0,"no-AI map placement or player call stays empty without native RideAi");
 Check(!MissionAiVehicle(vehicle),"a vehicle merely seen is not a mission AI unit (npcpost keeps the player's leash on it)");
 nativeReady=false;call(vehicle,true);MissionCrewVehicleFrame(vehicle);
 Check(MissionAiVehicle(vehicle),"RideAi makes it the mission's AI unit, before and after its crew arrives");
 Check(entries[0].requested && requests==0 && preparations==0,"one-shot native AI intent survives adapter not ready");
 nativeReady=true;MissionCrewVehicleFrame(vehicle);
 Check(requests==1 && preparations==1,"native AI vehicle gets crew once readiness completes without another script call");
 MissionCrewVehicleFrame(vehicle);Check(requests==1 && preparations==1,"ready intent does not repeat setup or spawn");
 ResetMissionCrew();requests=preparations=0;setupWorks=false;call(vehicle,true);
 MissionCrewVehicleFrame(vehicle);MissionCrewVehicleFrame(vehicle);
 Check(preparations==1 && requests==0 && entries[0].requested,"native setup fault retains provenance without frame-by-frame retries");
 setupWorks=true;call(vehicle,false);MissionCrewVehicleFrame(vehicle);
 Check(preparations==2 && requests==1,"new explicit native request can initialize after prior failure");
 ResetMissionCrew();requests=preparations=0;
 unsigned char legacySeat[edf::kSeatStride]{},legacyDummy[edf::kHumanPlayer+1]{};   // every byte SeatRider reads
 Put<void*>(vehicle,kSeats,legacySeat);Put<std::uint64_t>(vehicle,kSeatCount,1);
 Put<void*>(vehicle,0x4A8,ctrl);MissionCrewVehicleFrame(vehicle);
 Check(requests==0,"route data alone does not invent a rider for an empty map vehicle");
 Put<void*>(legacyDummy,0,image+edf::kDummyRiderVtable);
 Put<void*>(legacySeat,kSeatRider,legacyDummy);Put<void*>(legacySeat,kSeatRiderCtrl,ctrl);
 Check(MissionAiVehicle(vehicle),"a Dummy at the wheel is the stock RideAi's rider: a mission AI unit");
 MissionCrewVehicleFrame(vehicle);
 Check(requests==1 && preparations==1,"EDF5 BVM or snapshot Dummy is native AI intent even without slot50 interception");
 MissionCrewVehicleFrame(vehicle);
 Check(requests==1,"observed legacy rider is migrated once rather than recreating crew every frame");
 ResetMissionCrew();requests=preparations=0;alreadyCrewed=true;nativeReady=false;
 Put<void*>(legacySeat,kSeatRiderCtrl,nullptr);call(vehicle,true);MissionCrewVehicleFrame(vehicle);
 Check(!entries[0].dispatched && preparations==0,"an existing real pilot does not discard deferred native setup");
 nativeReady=true;MissionCrewVehicleFrame(vehicle);
 Check(entries[0].dispatched && preparations==1 && requests==0,"existing real crew keeps its identity after deferred setup");
 // A vacant earlier slot must not shadow the existing request later in the table.
 Entry* first=Observe(vehicle);
 entries[31]=*first;*first=Entry{};
 Check(Observe(vehicle)==&entries[31] && entries[31].dispatched,"lookup reaches matching identity past an empty slot");
 unsigned char replacement[16]{};
 Put<void*>(vehicle,kSelfCtrl,replacement);
 Check(Observe(vehicle)==first && !first->dispatched && !first->requested,"reused address starts with fresh intent");
 ResetMissionCrew();requests=preparations=0;alreadyCrewed=false;
 void* wingTable[80]{};wingTable[kRideSlot]=reinterpret_cast<void*>(&aircraft::FixedWingRide);
 Put<void*>(vehicle,0,wingTable);Put<void*>(vehicle,kSelfCtrl,ctrl);
 const auto wingRide=reinterpret_cast<RideFn>(wingTable[kRideSlot]);
 auto* const mem=image;stockVehicle=vehicle;
 image=reinterpret_cast<unsigned char*>(reinterpret_cast<std::uintptr_t>(&StockRide)-kStockRide);
 wingRide(vehicle,true);
 crewReady=true;config.enabled=false;wingRide(vehicle,false);
 image=mem;config.enabled=true;
 Check(stockRides==2 && !preparations && !MissionAiVehicle(vehicle),"inactive wing uses stock RideAi without recording plugin intent");
 MissionCrewVehicleFrame(vehicle);
 Check(!preparations && !requests,"ordinary player wing has no automatic mission crew");
 canSeat=false;
 wingRide(vehicle,true);MissionCrewVehicleFrame(vehicle);MissionCrewVehicleFrame(vehicle);
 Check(stockRides==2 && preparations==1 && !requests && !entries[0].dispatched && MissionAiVehicle(vehicle),
       "a replica retains the mission request without seating a pilot or invoking stock RideAi");
 canSeat=true;
 MissionCrewVehicleFrame(vehicle);MissionCrewVehicleFrame(vehicle);
 Check(stockRides==2 && preparations==1 && requests==1 && MissionAiVehicle(vehicle),
       "authority takes the pending wing request exactly once through its own table");
 VirtualFree(image,0,MEM_RELEASE);std::printf("mission_crew: %d checks passed\n",checks);
}
