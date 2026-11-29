// The vehicle weapons' queued list lives as long as the scene's resource group 2 (src/vehicle_weapons.h
// VehicleWeaponsSceneOver, called from src/mission.cpp ReleaseGroupHook): mission A queues a weapon, the group's release
// frees it, mission B's script preloads the same vehicle: queued again. A RETRY keeps the group: not queued again. And
// MissionStart's reset (kMissionState, after the script's preloads) only resets the log count, not what the script queued.
#include "vehicle_weapons.h"
#include <cstdio>
#include <string>
#include <vector>

namespace crew {
void Log(const char*,...) noexcept {}
}

namespace {
int failures=0;
void Expect(bool ok,const char* what) {
    if(!ok){++failures;std::printf("FAIL %s\n",what);}
}
std::vector<std::wstring> calls;
void FakePreload(void*,const wchar_t* path,std::int32_t group,std::int32_t) {
    if(group==2)calls.emplace_back(path);
}
int mgrDummy=0;
int Queue(const wchar_t* object) {
    return crew::QueueVehicleWeapons(&mgrDummy,&FakePreload,object,true);
}
}  // namespace

int main() {
    using namespace crew;
    // The bike: three weapon files in the stock table (no Mods/OBJECT beside this exe).
    const wchar_t* bike=L"app:/object/V503_BIKE.sgo";
    const int first=Queue(bike);
    Expect(first==3 && calls.size()==3,"mission A: the bike's three weapons queued in group 2");
    Expect(Queue(bike)==0 && calls.size()==3,"mission A again: nothing queued twice in one scene");

    // A RETRY: the group kept, MissionStart's reset (log count only), the script preloads the bike again.
    ResetVehicleWeapons();
    Expect(Queue(bike)==0 && calls.size()==3,"a RETRY keeps group 2: the weapons not queued again");

    // Mission A over: group 2 released. Mission B's script preloads the bike before MissionStart.
    VehicleWeaponsSceneOver();
    calls.clear();
    Expect(Queue(bike)==3 && calls.size()==3,"after group 2's release mission B's script queues the bike's weapons again");
    // MissionStart after the script's preloads: what the script queued stays queued for the plugin's own vehicles.
    ResetVehicleWeapons();
    Expect(Queue(bike)==0 && calls.size()==3,"MissionStart does not forget what mission B's script queued");
    // The sidecar shares the bike's guns and fuel: none queued again in the same scene.
    Expect(Queue(L"app:/object/V613_BIKE.sgo")==0 && calls.size()==3,"a vehicle sharing the weapons queues none again");

    if(failures){std::printf("vehicle_weapons_scene_test: %d failures\n",failures);return 1;}
    std::printf("vehicle_weapons_scene_test: OK\n");
    return 0;
}
