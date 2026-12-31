// The weapons of the local player's seat on a stock vehicle (payload.h, docs/re/stock-payload-re.md), and the stock
// vehicles' switchable stores (the user, 2026-10-06: "原版载具也补充上可切换载荷的设定"; 2026-10-07: "给载具应有的多种挂载
// 增加多种挂载。例如原版坦克、aa车、直升机等" "应该有的都得有，比如导弹车").
//  - The readout: every frame the player sits in a stock vehicle (no plugin body: the plugin's aircraft have their
//    cockpit, playerjet.cpp), the seat's weapons (seat +0xC8 holders, docs/re/aim-line-re.md) in holder order, the fuel tank
//    every seat lists (V_FUEL01) left out: the weapon's own name (weapon +0x1B0, the game's language), its rounds and
//    full load, and its reload as the game's own weapon gauge reckons it (0x692100, §3): loaded while rounds are left,
//    else 1 - frames left (+0xE68) / ReloadTime (+0x20C), or an energy weapon's charge (+0xE7C over
//    EnergyChargeRequire +0x22C); a ReloadTime below 0 reloads never. Which control fires each one is the vehicle
//    class's input as read (§2): the 506 (N9 Eros, the 602) fires holders 0 and 1 on the primary trigger and holder 2
//    on the secondary button (fire bytes +0x2020 / +0x2021, slot 57 0x61B710), the 409 holder 0 / holder 1 (slot 57
//    0x64AF90), the 403 seat i's primary holder i (0x5FEC38), the Titan 404 seat i's primary holder i and its left
//    trigger holder i + 3 (0x5FFCA8), the flak 603 and the 503 bike holders 0 and 1 together (0x6214A4, 0x618239);
//    another class's seat with one weapon fires it on the primary trigger (M: every class read does), with more the
//    plugin has not read which (`other`: a mech's arms, each on a control of its own).
//  - The stores (ini StockVehicleStores, or the older StockHeliStores; tools/make_stock_stores.py hangs them on the
//    requests of the tanks, the flak, the missile launcher, the Grape, the bikes and the helicopters, holders after the
//    stock ones that stores.cpp builds): catalogued stores (IsStoreWeapon) on the seat ride one stock
//    control, the seat's second one when a stock weapon is on it (the helicopters' missile, the Titan's gatling), else
//    its first (the gun). The jets' switch (PlayerJetSwitchKey R, pad LB; the Car's X: SwitchButton) goes round that control's stock weapon and the
//    stores as the player jets' does (playerjet.cpp Stores): its press to the next with rounds, one spent for good (no
//    reload coming) to the next by itself. With a store picked the control still pulls its stock weapons' triggers
//    (every stock vehicle fires through the holder pull 0x62C000, in whichever slot it fires: 55, 57, the bike's 5);
//    the pull is taken over (PullHook) and lands on the store picked instead: the trigger latch (weapon +0x139) the
//    weapon's own update reads and clears (0x6935B2). A store's lock beeps in the cockpit's tone (jetaudio.cpp
//    LockTone: jetsound.cpp keeps the stores' stock lock beeps quiet), the stock missile's are its own; helisight.cpp's
//    mark follows the pick (PayloadPicked). A seat with no store is left to the stock input, and so is a seat whose
//    stores ride no stock weapon of a control read for its class.
//  - The own fire keys (StoreSpec::fireKey, docs/notes/multi-weapon-keys.md; the user, 2026-10-30: 「不是只有两个攻击按键的，很多
//    东西可以同时发射，不一定需要切换副挂载才行。多加几个按键的事情」): a vehicle's weapons that fire together each have a
//    key of their own, the second trigger (the V603's otherwise unread one: its weapons one launcher's rounds, cycled on
//    VehicleSecondarySwitchKey) or one of the extra keys VehicleFire3Key..6 (one weapon each), held at once with the
//    primary. An NPC crew fires them all (NpcSecondarySelect, NpcOwnWeaponsFire). An auto turret (StoreSpec::autoTurret)
//    is a gunner seat's own turret alone: with nobody in that seat and the auto turrets on (VehicleAutoTurretKey) it lays
//    itself on an enemy (seat_turret.cpp) and fires on a shot (HasShot, UnmannedTurretsFire); its rider fires it on the
//    seat's trigger. A weapon on the driver's keys is the driver's to fire: it rides his aim, and pulling it by itself
//    whenever that aim crossed an enemy was no turret (the player, 2026-11-21: 「载具的某些副炮塔能自动开火真的对劲吗，
//    怎么感觉怪怪的」; vcobjects Store.auto). Every one of them is pulled through FireSeat (ControlOf: who pulls it).
#include "edf/input_source.h"
#include "step_fresh.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "scene.h"
#include "plugin_body.h"
#include "heli.h"
#include "map.h"
#include "netprobe.h"
#include "vhud.h"
#include "payload.h"
#include "ammo_ballistics.h"
#include <algorithm>
#include "npcai.h"
#include "support_call.h"
#include "transport.h"
#include "jetaudio.h"
#include "layout.h"
#include "memory.h"
#include "lockon.h"
#include "stores.h"
#include "twin_cadence.h"
#include "retired_loadout.h"
#include "edf/weapon.h"
#include "online_authority.h"
#include "object_net_transport.h"
#include "seat_net.h"
#include "plugin_net.h"
#include "tactical.h"
#include <cmath>
#include <cstring>
#include <cwchar>

namespace crew {
namespace {
constexpr std::size_t kWeaponName=0x1B0,kWeaponTrigger=0x139,kWeaponCapacity=0x248,kWeaponReloadTime=0x20C,
                      kWeaponChargeNeed=0x22C,kWeaponReloadLeft=0xE68,kWeaponCharge=0xE7C;
constexpr std::size_t kSeatPad=0x2B0,kSeatButtons=0x2E8;
constexpr std::uint16_t kButtonLB=0x10,kButtonX=0x04;
// Handoff freshness by the scene step (step_fresh.h): the player's readout / the UI snapshot are published every step
// the player sits in a payload seat (PayloadFrame), so kEveryStep; a pick is refreshed by its seat's controller (the
// player's PayloadFrame every step, an NPC gunner's native seat-fire / gunner pass at the AI's pace), so it keeps the
// old 200 ms of a 60-step second, as steps: a slow frame no longer ages a pick its controller set in the last step.
// The basis of 12: the old window, 200 ms, at the scene's 60 steps a second (docs/re/perf-probe-re.md §1). The NPC pass's
// interval was never measured (no report of a pick lapsing under 200 ms between passes), so at the normal rate the
// allowance is the same as before and only a slow frame's aging is gone. Not a tuned value: a pass slower than 12 steps
// would lapse here as it did under 200 ms.
constexpr stepfresh::Step kPickFreshSteps=12;
constexpr float kCoaxNpcM=900.0f;                 // an NPC crew's coaxial gun: targets this close (HasShot; a 7.62 mm
                                                  // coax's point-target reach, where its tracer burns out)
constexpr float kCoaxCone=0.05f;                  // ...within this of its line (rad, ~3 degrees)
constexpr float kOwnCone=0.05f;                   // a gun on its own key fired by itself (an auto turret, an NPC's): an
                                                  // enemy within this of its muzzle's line (rad, ~3 degrees)
// A coax belt is linked four ball to one tracer (CoaxBelt). The round's colour is the weapon's AmmoColor, four floats
// at +0x8D0 in the round template (+0x830) fire copies into each round it makes (docs/re/boarding-re.md §2: 0x68D978
// writes it there, 0x69712F copies the block; only the drawing reads the round's copy). Keep these equal to
// pylib/vcobjects.py COAX_TRACER / COAX_BALL / COAX_TRACER_EVERY (tests/test_stock_store_loadouts.py).
constexpr std::size_t kWeaponAmmoColor=0x8D0;
constexpr int kCoaxTracerEvery=5;
constexpr float kCoaxTracer[4]={3.0f,1.0f,0.35f,1.0f};   // red-orange (NATO M62 / M276); the weapon file's own colour
constexpr float kCoaxBall[4]={0.3f,0.28f,0.26f,0.1f};    // ball: a faint streak (the game draws every round)
constexpr int kTracked=64;

// The classes whose fire was read (§2); the vtables as crew.cpp kClasses has them. The 505 / 601 tanks and the Car (the
// Grape, edf41bike.cpp's kCarVtable: the Car's own vtable, not the 607 / 60X trucks sharing its input) by their input
// as read (docs/re/stock-payload-re.md §2.1): which seat controls each leaves unread (FreeSecondary, SwitchButton).
enum class Class { other, heli506, heli409, tank403, tank404, flak603, bike503, tank505, tank601, car };
constexpr unsigned kVt403=0x17D8FA0,kVt404=0x17D9458,kVt603=0x17DC620,kVt503=0x17DA508,kVt505=0x17DADB0,kVt601=0x17DC250,
                   kVtCar=0x17E01B0;
Class ClassOf(const void* v) noexcept {
    const auto vt=At<std::uintptr_t>(v,0)-reinterpret_cast<std::uintptr_t>(image);
    return vt==kVt506 ? Class::heli506 : vt==kVt409 ? Class::heli409 : vt==kVt403 ? Class::tank403 : vt==kVt404 ? Class::tank404 :
           vt==kVt603 ? Class::flak603 : vt==kVt503 ? Class::bike503 : vt==kVt505 ? Class::tank505 : vt==kVt601 ? Class::tank601 :
           vt==kVtCar ? Class::car : Class::other;
}

// The switch's state per vehicle the player sits in: the weapon picked, the switch down last frame.
// `remote`: another machine's choice for a seat it runs (RemotePick), applied here so this copy's pulls land on it too.
// `secondary`: the intrinsic weapon the seat's own secondary fires (IndependentSecondary: the BMPT's Ataka or 9M120F),
// chosen apart from `weapon` (the primary's belt): the two controls fire at once, each its own pick.
struct Pick { ObjRef ref; unsigned seat; std::int32_t controller; unsigned char* weapon; unsigned char* secondary; bool held,ownHeld,listed,npc,nativeControl,remote; stepfresh::Step seen; unsigned char* from[kMostPayload]; unsigned char* to[kMostPayload]; int redirects; };
Pick picks[kTracked]{};
// Online (seat_net.h Pick): the pick of a seat another machine runs (its player's, or the NPC gunner of the machine that
// runs it), as its last message said: the weapon by its holder in the vehicle's holder array. And what this machine last
// sent for a seat it runs (sent again on a change, else every kPickRefreshMs).
struct RemotePick { ObjRef ref; unsigned seat; std::int32_t holder,controller; bool npc; ULONGLONG at; };
RemotePick remotes[kTracked]{};
// Each seat's sender watermarks, apart from the records (object_net.h StreamGates): a record dropped when stale or taken
// for another seat keeps its seat's gate, so a delayed older pick is never admitted again. Dropped with the vehicle,
// the room's members (plugin_net::RoomGeneration) and the mission (ResetPayload).
object_net::StreamGates<kTracked*2,64> pickGates;
std::uint32_t pickGatesRoom=0;
struct SentPick { ObjRef ref; unsigned seat; std::int32_t holder; ULONGLONG at; };
SentPick sentPicks[kTracked]{};
bool pickNetOk=false;
// One tracked local player's fire-control view. Store selection remains independent and keeps its old contract.
struct SightPick { ObjRef vehicle,human; unsigned seat; PayloadFire control=PayloadFire::primary; bool primaryHeld,secondaryHeld; };
SightPick sightPick{};
PayloadReadout latest{};
stepfresh::Step latestStep=0;
// The local player's auto turrets switched on (1) / off (0) this mission; -1: as the ini's AutoTurrets says.
int autoTurretsSet=-1;
bool autoTurretHeld=false;
bool AutoTurretsOn() noexcept { return autoTurretsSet<0 ? Cfg().autoTurrets : autoTurretsSet!=0; }

// UI request transport: only immutable numbers cross threads. Native identities are
// kept on the game thread and compared again before a queued selection is applied.
struct ChoiceIdentity { const void* weapon; const void* holder; const void* ctrl; const void* spec; PayloadFire fire; bool selectable; };
struct ChoiceContext {
    ObjRef vehicle,human; const void* seatObject; int seat,count; Class kind; bool enabled,aircraft;
    ChoiceIdentity entry[kMostPayload]; std::uint64_t token;
};
ChoiceContext choiceContext{};
PayloadReadout selectableLatest{};
stepfresh::Step selectableAt=0; // the step published; protected with the complete readout by choiceLock
std::uint64_t nextChoiceToken=0; // never reset across missions: delayed UI clicks cannot alias a new snapshot
struct ChoiceRequest { std::uint64_t token; int seat,entry; stepfresh::Step posted; };
struct ChoicePublication { std::uint64_t token; int seat,count; bool selectable[kMostPayload]; stepfresh::Step at; };
SRWLOCK choiceLock=SRWLOCK_INIT;
ChoiceRequest choiceRequest{};
ChoicePublication choicePublication{};
void ClearChoiceContext(const void* vehicle=nullptr) noexcept {
    if(vehicle && choiceContext.vehicle.obj!=vehicle)return;
    choiceContext=ChoiceContext{};
    AcquireSRWLockExclusive(&choiceLock);
    selectableLatest=PayloadReadout{};selectableAt=0;
    choiceRequest=ChoiceRequest{};choicePublication=ChoicePublication{};
    ReleaseSRWLockExclusive(&choiceLock);
}
void PublishChoices(unsigned char* v,unsigned char* const* ws,PayloadReadout& r,bool aircraft=false,const Store* stores=nullptr) noexcept {
    ChoiceContext next{};
    next.aircraft=aircraft;
    next.vehicle=ObjRef::Of(v);next.human=ObjRef::Of(PlayerHuman());next.seat=r.seat;
    next.seatObject=SeatAt(v,static_cast<unsigned>(r.seat));next.count=r.count;next.kind=ClassOf(v);
    const auto holders=At<unsigned char* const*>(next.seatObject,kSeatWeapons);
    const auto count=At<std::uint64_t>(next.seatObject,kSeatWeaponCount);
    bool same=choiceContext.vehicle.Is(v) && choiceContext.human.Is(PlayerHuman()) && choiceContext.seat==next.seat &&
              choiceContext.seatObject==next.seatObject && choiceContext.count==next.count && choiceContext.kind==next.kind && choiceContext.aircraft==next.aircraft;
    for(int i=0;i<r.count;++i) {
        auto& e=next.entry[i];e.weapon=ws[i];e.spec=stores ? stores[i].spec : nullptr;e.fire=r.entry[i].fire;e.selectable=r.entry[i].selectable;
        next.enabled=next.enabled || e.selectable;
        if(count<=16 && Readable(holders,count*8))for(std::uint64_t h=0;h<count;++h)
            if(Readable(holders[h],kHolderWeapon+8) && At<const void*>(holders[h],kHolderWeapon)==ws[i]) {
                e.holder=holders[h];e.ctrl=At<const void*>(holders[h],kHolderCtrl);break;
            }
        const auto& old=choiceContext.entry[i];
        same=same && e.weapon==old.weapon && e.holder==old.holder && e.ctrl==old.ctrl && e.spec==old.spec && e.fire==old.fire && e.selectable==old.selectable;
    }
    same=same && next.enabled==choiceContext.enabled;
    if(!same){if(++nextChoiceToken==0)++nextChoiceToken;next.token=nextChoiceToken;}
    else next.token=choiceContext.token;
    choiceContext=next;
    r.selectionToken=next.enabled ? next.token : 0;
}
// Publish only after the selection result is final. Request admission metadata and
// the complete UI readout share one lock/epoch; the draw thread sees no game pointers.
void PublishSelectableSnapshot(const PayloadReadout& r) noexcept {
    AcquireSRWLockExclusive(&choiceLock);
    selectableLatest=r;selectableAt=stepfresh::Now();
    choicePublication=ChoicePublication{};choicePublication.token=r.selectionToken;choicePublication.seat=r.seat;
    choicePublication.count=r.count;choicePublication.at=selectableAt;
    for(int i=0;i<r.count;++i)choicePublication.selectable[i]=r.entry[i].selectable;
    ReleaseSRWLockExclusive(&choiceLock);
}

int ConsumeChoice(const PayloadReadout& r) noexcept {
    AcquireSRWLockExclusive(&choiceLock);
    const auto request=choiceRequest;choiceRequest=ChoiceRequest{};
    ReleaseSRWLockExclusive(&choiceLock);
    return request.token && request.token==r.selectionToken && request.seat==r.seat && request.entry>=0 && request.entry<r.count &&
        stepfresh::Fresh(request.posted) && r.entry[request.entry].selectable ? request.entry : -1;
}

Pick* PickFor(const void* v,unsigned seat,stepfresh::Step step) noexcept {
    Pick* slot=nullptr;
    for(auto& p:picks) {
        if(p.ref.Is(v) && p.seat==seat)return &p;
        if(!slot && (!p.ref || (p.ref.obj==v && !p.ref.Is(v)) || !stepfresh::Fresh(p.seen,step,kPickFreshSteps*10)))slot=&p;
    }
    if(slot){*slot=Pick{};slot->ref=ObjRef::Of(v);slot->seat=seat;slot->seen=step;}
    return slot;
}
Pick* FindPick(const void* v) noexcept {
    for(auto& p:picks)if(p.ref.Is(v) && !p.npc && !p.remote && p.seat<SeatCount(static_cast<const unsigned char*>(v)) &&
        SeatRider(SeatAt(static_cast<unsigned char*>(const_cast<void*>(v)),p.seat))==Rider::player &&
        At<const void*>(SeatAt(static_cast<unsigned char*>(const_cast<void*>(v)),p.seat),kSeatRider)==PlayerHuman())return &p;
    return nullptr;
}

// Whether the virtual key `vk` is down while the game has the foreground (0: never).
bool KeyDown(int vk) noexcept {
    if(vk<=0 || MapHoldsKeys())return false;   // the map view holds the player's keys (map.cpp)
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId() && (edf::AsyncKey(vk)&0x8000)!=0;
}

// The reload as the stock gauge 0x692100 reckons it (see the top).
void Reload(const unsigned char* w,std::int32_t rounds,float* ready,float* sec) noexcept {
    *ready=1.0f;*sec=0.0f;
    if(rounds>0)return;
    const std::int32_t time=At<std::int32_t>(w,kWeaponReloadTime),left=At<std::int32_t>(w,kWeaponReloadLeft);
    const float need=At<float>(w,kWeaponChargeNeed),charge=At<float>(w,kWeaponCharge);
    float r=0.0f;
    if(std::isfinite(need) && need>0.0f)r=std::isfinite(charge) ? 1.0f-charge/need : 0.0f;
    else if(time>0)r=1.0f-static_cast<float>(left)/static_cast<float>(time);
    *ready=r<0.0f ? 0.0f : r>1.0f ? 1.0f : r;
    if(time>=0 && left>0)*sec=static_cast<float>(left)/60.0f;
}

// A weapon spent for good: no rounds and no reload coming (ReloadTime < 0, 0x692152).
bool Spent(const unsigned char* w) noexcept {
    return At<std::int32_t>(w,kWeaponAmmo)<=0 && At<std::int32_t>(w,kWeaponReloadTime)<0;
}

void CopyName(const unsigned char* w,wchar_t* out,std::size_t size) noexcept {
    out[0]=L'\0';
    const auto name=At<const wchar_t*>(w,kWeaponName);
    if(name && size) {
        std::size_t n=0;
        while(n+1<size) {
            // Stop at NUL or the first unreadable character. Validate
            // one page at a time, including an unaligned split wchar.
            const auto offset=reinterpret_cast<std::uintptr_t>(name+n)&4095u;
            const auto room=(4096u-offset)/sizeof(wchar_t);
            const auto take=(std::min)(room ? room : std::size_t{1},size-1-n);
            if(!Readable(name+n,take*sizeof(wchar_t)))break;
            const auto stop=n+take;
            while(n<stop && name[n]){out[n]=name[n];++n;}
            if(n!=stop)break;
        }
        out[n]=L'\0';
    }
    if(out[0])return;
    std::size_t n=0;
    const wchar_t* f=WeaponFile(w,&n);
    if(!f)return;
    if(n>=size)n=size-1;
    std::memcpy(out,f,n*sizeof(wchar_t));out[n]=L'\0';
}

// The vehicle holder index of seat holder `h` (veh +0x638 array), or -1.
std::int64_t HolderIndex(const unsigned char* v,const unsigned char* h) noexcept {
    const auto base=At<const unsigned char*>(v,kHolders);
    const auto count=At<std::uint64_t>(v,kHolderCount);
    if(!base || h<base || count>64)return -1;
    const auto off=static_cast<std::uint64_t>(h-base);
    return off%kHolderStride==0 && off/kHolderStride<count ? static_cast<std::int64_t>(off/kHolderStride) : -1;
}

// A coaxial machine gun (tools/make_stock_stores.py COAX; the user, 2026-10-11: 「应该有同轴机枪的坦克增加同轴机枪」).
bool IsCoaxSpec(const StoreSpec* spec) noexcept { return spec && spec->role==StoreRole::coax; }
bool IsCoax(const unsigned char* w) noexcept { return IsCoaxSpec(StoreOf(w)); }
// The coax's next round as its belt has it (kCoaxTracerEvery): a tracer when the rounds left are a multiple of it,
// else ball. Written before every pull (the player's and the NPC crew's): the weapon fires at most one round a frame
// (FireInterval 4-5), each with the colour of the count it leaves from, so the belt's rhythm holds whichever comes
// first in a frame, this write or the weapon's update. Only on the EDF.dll whose AmmoColor write and fire copy were
// read (coaxBeltOk, InstallPayload); otherwise every round is the file's tracer, as before.
bool coaxBeltOk=false;
void CoaxBelt(unsigned char* w) noexcept {
    if(!coaxBeltOk || !Readable(w,kWeaponAmmoColor+sizeof(kCoaxTracer)))return;
    const std::int32_t left=At<std::int32_t>(w,kWeaponAmmo);
    std::memcpy(w+kWeaponAmmoColor,left%kCoaxTracerEvery==0 ? kCoaxTracer : kCoaxBall,sizeof(kCoaxTracer));
}
constexpr unsigned kAmmoColorInit=0x68D978,kFireCopy=0x69712F;   // the same bytes boarding.cpp checks
const unsigned char kAmmoColorInitCode[]={0x0F,0x28,0x45,0x50,0x0F,0x11,0x86,0xD0,0x08,0x00,0x00};   // movups [rsi+0x8D0]
const unsigned char kFireCopyCode[]={0x49,0x8D,0x97,0x30,0x08,0x00,0x00};                           // lea rdx,[r15+0x830]

// The main gun's firing motion stays the main gun's (the user, 2026-10-12: 「同轴机枪开火的时候主炮会伸缩」;
// docs/feedback/feedback-2026-10-12-coax-recoil.md). VehicleBase slot 5 0x630250 calls the class's slot 48 for each holder whose
// gun fired this frame. The Blacker 505's (0x61AEA0) and the Varius 601's (0x620960) slot 48 first run the VehicleBase
// part 0x62EA10 (the camera kick from the gun's recoil strength +0xBD8), then play the class's firing motion
// 0x116BFC0(veh+0x1170, [veh+0x2AC0], [veh+0x2AC8], 1) at 0x61AEE6 / 0x6209A6 -- the motion that runs 'cannon_slide',
// the main gun's recoil travel -- without looking at which holder fired, then push the hull by the mount's BodyRecoil
// (0x5F9FB0). The coax is one more holder (tools/make_stock_stores.py COAX), so every coax round ran the main gun back
// and out. For a coax holder only the VehicleBase part runs: the hull push it skips is the coax mount's BodyRecoil
// [0, 0] (make_stock_stores._params), nothing. The Grape's slot 48 (Car 0x65A740) plays no motion: left alone.
// Installed after gunnerrecoil.cpp (plugin.cpp), which checks these slots are stock and calls them through the vtable.
using FiredFn=void(__fastcall*)(unsigned char*,unsigned char*);
constexpr std::size_t kSlotFired=48;
constexpr unsigned kVehicleFired=0x62EA10,kPlayMotion=0x116BFC0;
struct MotionClass { unsigned vtable,fired,motionCall; const char* name; };
constexpr MotionClass kMotionClasses[]={{0x17DADB0,0x61AEA0,0x61AEE6,"505_Tank"},{0x17DC250,0x620960,0x6209A6,"601_Tank"}};
constexpr int kMotionClassCount=static_cast<int>(sizeof(kMotionClasses)/sizeof(kMotionClasses[0]));
constexpr unsigned kFiredVehicleCallAt=0x10;   // fired+0x10: call 0x62EA10 (both classes)
void* firedNext[kMotionClassCount]{};

bool CoaxHolder(const unsigned char* holder) noexcept {
    __try {
        const unsigned char* const w=holder ? At<const unsigned char*>(holder,kHolderWeapon) : nullptr;
        return w && IsCoax(w);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

template<int I> void __fastcall CoaxAwareFired(unsigned char* v,unsigned char* holder) {
    if(CoaxHolder(holder))reinterpret_cast<FiredFn>(image+kVehicleFired)(v,holder);
    else reinterpret_cast<FiredFn>(firedNext[I])(v,holder);
}
constexpr FiredFn kCoaxAwareFired[]={&CoaxAwareFired<0>,&CoaxAwareFired<1>};
static_assert(sizeof(kCoaxAwareFired)/sizeof(kCoaxAwareFired[0])==kMotionClassCount,"one hook per class");

// Whether a rel32 call at `at` lands on `target` (RVAs). Under __try (the image may not be EDF.dll).
bool CallsTo(unsigned at,unsigned target) noexcept {
    if(image[at]!=0xE8)return false;
    std::int32_t rel=0;
    std::memcpy(&rel,image+at+1,sizeof(rel));
    return static_cast<std::int64_t>(at)+5+rel==static_cast<std::int64_t>(target);
}

int InstallCoaxMotion() noexcept {
    int hooked=0;
    for(int i=0;i<kMotionClassCount;++i) {
        const MotionClass& c=kMotionClasses[i];
        bool read=false;
        __try {
            read=reinterpret_cast<void**>(image+c.vtable)[kSlotFired]==image+c.fired &&
                 CallsTo(c.fired+kFiredVehicleCallAt,kVehicleFired) && CallsTo(c.motionCall,kPlayMotion);
        } __except(EXCEPTION_EXECUTE_HANDLER) { read=false; }
        if(!read){Log("COAX MOTION %s: slot 48 is not the one read (the coax still runs the main gun's motion)",c.name);continue;}
        if(!edf::ChainVtableSlot(reinterpret_cast<void**>(image+c.vtable)+kSlotFired,reinterpret_cast<void*>(kCoaxAwareFired[i]),
                                 &firedNext[i])) {
            Log("COAX MOTION %s: slot 48 patch failed",c.name);
            continue;
        }
        ++hooked;
    }
    return hooked;
}

// Whether class `c`'s stock input leaves the seat's second trigger (seat +0x2E0: a pad's LT, the key config row's first
// key) unread, so a coaxial gun can have it: only the classes read to leave it so (docs/re/stock-payload-re.md §2.1). The
// 505 and 601 (0x61ACD0 / 0x620790, TankBase's drive 0x67EF80) read the primary trigger and the left stick alone. Not the
// Car: +0x2E0 is its throttle (0x65A548), so a coax there fired whenever the Grape drove forward (the player, 2026-11-08,
// docs/feedback/feedback-2026-11-08-grape-keys.md); its coax has a fire key of its own (vcobjects.STOCK_MOUNTS). A class not read
// gives nothing away.
constexpr bool FreeSecondary(Class c) noexcept { return c==Class::tank505 || c==Class::tank601; }
// The seat button (seat +0x2E8, docs/re/stores-re.md §4) that goes round the primary's cycle on a pad: LB, which none of the
// read classes but the Car reads; the Car brakes / reverses on it (0x65A551) and handbrakes on A (0x01), blows its horn
// on L3 (0x40), and leaves RB (0x20: its slot 83 a bare ret) and X unread: X there (RB is VehicleFire4Button's, its coax).
constexpr std::uint16_t SwitchButton(Class c) noexcept { return c==Class::car ? kButtonX : kButtonLB; }
// --- Who pulls each weapon's trigger (ControlOf), whether it has a shot (HasShot), and the one pull (FireSeat): the
// player's seat, its auto turrets and an NPC crew all fire through these (the user, 2026-10-30: 「让他可以统一函数之类的
// 方便后续维护」; docs/notes/multi-weapon-keys.md「统一接口」).
// `cycle`: the seat's stock controls and the stores riding them (FireOf: the primary's / the secondary's cycle, PullHook's
// redirect). `coax`: the coaxial gun (the second trigger where the class leaves it unread; an NPC crew's on a shot of its
// own). `second`: the V603's otherwise unread second trigger, its weapons one launcher's rounds (their own cycle,
// Switch). `key`: an extra fire key 3..kFireLastKey, one weapon each, or a gunner seat's own trigger. `autoTurret`: a
// gunner seat's own turret that lays and fires itself with nobody in the seat (StoreSpec::autoTurret: only those).
// The second trigger only where the class's stock input leaves it unread: V603 consumes only its primary trigger (the
// authored BMPT explicitly equips its spare secondary); a catalogue flag cannot claim an unread input on another class or
// replace a native secondary weapon. The extra keys are no stock input at all: a catalogued store's holder is never
// pulled by any class's own fire (only the plugin's redirect reaches it), so its latch is the key's alone on every class.
enum class Source : std::uint8_t { cycle, coax, second, key };
struct Control { Source source=Source::cycle; unsigned char key=0; bool autoTurret=false; };
// Only the V603 leaves its secondary trigger free for an independent launcher.
bool CanAimSecondary(Class c) noexcept {return c==Class::flak603;}
// `spec`: the weapon's StoreOf (ReadSeat looks it up once a weapon, not once a question).
Control ControlOfSpec(Class c,const StoreSpec* spec) noexcept {
    if(!spec || spec->nativeControl)return {};
    // A gunner seat's own weapon (its own turret, seat_turret.cpp): that seat's primary trigger, which the V603 reads on
    // seat 0 alone (docs/re/independent-seat-re.md).
    if(spec->seat && c==Class::flak603)return {Source::key,kSeatTriggerKey,spec->autoTurret};
    if(spec->fireKey==kSecondTriggerKey && CanAimSecondary(c))return {Source::second,kSecondTriggerKey,false};
    if(spec->fireKey>kSecondTriggerKey && spec->fireKey<=kFireLastKey)return {Source::key,spec->fireKey,false};
    if(spec->role==StoreRole::coax)return {Source::coax,0,false};
    return {};
}
Control ControlOf(Class c,const unsigned char* w) noexcept { return ControlOfSpec(c,StoreOf(w)); }
// The weapons on the second trigger (the BMPT's missiles): one launcher's rounds, its own cycle (Switch).
bool IndependentSecondary(Class c,const unsigned char* w) noexcept { return ControlOf(c,w).source==Source::second; }
bool HasOwnKeys(const PayloadReadout& r) noexcept {
    for(int i=0;i<r.count;++i)if(r.entry[i].key)return true;
    return false;
}
// An auto turret's weapon (its control on its class, ControlOf).
bool AutoTurret(const Control& k) noexcept { return k.key && k.autoTurret; }
bool SwitchSecondary(Class c,const unsigned char* w,const PayloadEntry& entry) noexcept {
    return entry.fire==PayloadFire::secondary && !entry.coax && !IndependentSecondary(c,w);
}

// `weapons`: the seat's stock weapons (its stores left out). `playerSeat`: the readout of a player's seat (an NPC's
// selection treats a coaxial gun as one more store, fired through the redirected primary pull: NpcPayloadSelect).
// `spec` / `store`: the weapon's StoreOf and IsStoreWeapon, read once by ReadSeat.
PayloadFire FireOf(Class c,unsigned seat,std::int64_t holder,const StoreSpec* spec,bool store,int weapons,bool playerSeat=true) noexcept {
    const std::int64_t s=static_cast<std::int64_t>(seat);
    // EDF6VC_ also names native drill/Katyusha/Proteus weapons. Only catalogued add-on stores are redirectable.
    if(const unsigned char key=ControlOfSpec(c,spec).key)return key==kSecondTriggerKey ? PayloadFire::secondary : PayloadFire::key;
    if(store && !(spec && spec->nativeControl)) {
        // A coax with no key of its own: the second trigger where the class leaves it unread, else no control (never
        // one more choice of the main gun's cycle).
        if(playerSeat && IsCoaxSpec(spec))return FreeSecondary(c) ? PayloadFire::secondary : PayloadFire::other;
        return PayloadFire::store;
    }
    switch(c) {
        case Class::heli506: return holder==0 || holder==1 ? PayloadFire::primary : holder==2 ? PayloadFire::secondary : PayloadFire::other;
        case Class::heli409: return holder==0 ? PayloadFire::primary : holder==1 ? PayloadFire::secondary : PayloadFire::other;
        case Class::tank403: return holder==s ? PayloadFire::primary : PayloadFire::other;
        case Class::tank404: return holder==s ? PayloadFire::primary : holder==s+3 ? PayloadFire::secondary : PayloadFire::other;
        case Class::flak603: case Class::bike503: return holder==0 || holder==1 ? PayloadFire::primary : PayloadFire::other;
        default: return weapons==1 ? PayloadFire::primary : PayloadFire::other;
    }
}

// The seat the first local player sits in, -1 with none.
int PlayerSeatOf(unsigned char* v) noexcept {
    const unsigned count=SeatCount(v);
    for(unsigned i=0;i<count;++i)if(SeatRider(SeatAt(v,i))==Rider::player &&
        At<const void*>(SeatAt(v,i),kSeatRider)==PlayerHuman())return static_cast<int>(i);
    return -1;
}

// Revisit the live holders on every selection and pull. A secondary or
// unmanned turret needs the weapons but not the HUD or primary redirects.
int ReadWeapons(unsigned char* v,unsigned seat,unsigned char** ws,std::int64_t* index=nullptr) noexcept {
    const auto s=SeatAt(v,seat);
    const auto holders=At<unsigned char* const*>(s,kSeatWeapons);
    const auto n=At<std::uint64_t>(s,kSeatWeaponCount);
    if(n>16 || !Readable(holders,n*8))return 0;
    int count=0;
    for(std::uint64_t i=0;i<n && count<kMostPayload;++i) {
        if(!Readable(holders[i],kHolderWeapon+8))continue;
        const auto ctrl=At<const unsigned char*>(holders[i],kHolderCtrl);
        if(!Readable(ctrl,12) || At<std::int32_t>(ctrl,8)<=0)continue;
        unsigned char* const w=At<unsigned char*>(holders[i],kHolderWeapon);
        if(!Readable(w,kWeaponCharge+4) || IsFuelTank(w))continue;
        if(RetiredLoadout(w)){ReportRetiredLoadout();continue;}
        if(index)index[count]=HolderIndex(v,holders[i]);
        ws[count++]=w;
    }
    return count;
}

// Specs live for this read only. Never retain a weapon or rider across a change
// of seat, authority, firing step or loadout.
int ReadSeat(unsigned char* v,unsigned seat,Class c,unsigned char** ws,PayloadReadout& r,bool playerSeat=true) noexcept {
    std::int64_t index[kMostPayload];
    const int count=ReadWeapons(v,seat,ws,index);
    const StoreSpec* specs[kMostPayload];
    bool stores[kMostPayload];
    int stock=0;
    for(int i=0;i<count;++i) {
        specs[i]=StoreOf(ws[i]);
        // Preserve the generic-store fallback for weapons without a role.
        stores[i]=specs[i]!=nullptr || IsStoreWeapon(ws[i]);
        stock+=stores[i] && !(specs[i] && specs[i]->nativeControl) ? 0 : 1;
    }
    for(int i=0;i<count;++i) {
        PayloadEntry& e=r.entry[i];
        e=PayloadEntry{};
        const auto rounds=At<std::int32_t>(ws[i],kWeaponAmmo);
        e.rounds=rounds>0 ? rounds : 0;
        if(playerSeat) {
            CopyName(ws[i],e.name,_countof(e.name));
            const auto cap=At<std::int32_t>(ws[i],kWeaponCapacity);
            e.capacity=cap>0 ? cap : 0;
            Reload(ws[i],rounds,&e.ready,&e.reloadSec);
            e.homing=At<std::int32_t>(ws[i],kWeaponLockon)==kHoming;
        }
        e.fire=FireOf(c,seat,index[i],specs[i],stores[i],stock,playerSeat);
        e.coax=IsCoaxSpec(specs[i]);
        const Control k=ControlOfSpec(c,specs[i]);
        e.key=k.key;
        e.autoTurret=AutoTurret(k);
    }
    return count;
}

void Lock(unsigned char* w) noexcept {
    if(!IsStoreWeapon(w))return;   // the stock missile beeps itself
    float at[3],progress=0.0f;
    const int lock=WeaponLock(w,at,&progress);
    audio::LockTone(lock,progress,w,WeaponLockTarget(w,lock));
}

// Redirects belong to one live vehicle and seat; NPC and local-player seats coexist.
void ClearRedirect(const void* v) noexcept {
    for(auto& p:picks)if(!v || p.ref.obj==v)p.redirects=0;
}
// A seat another machine runs: no player of this machine in it and no NPC gunner this machine runs; a player's pick
// needs that machine's player there (another machine's player copied here, IsAnyPlayer).
bool RemoteSeat(const unsigned char* v,const unsigned char* seat,bool npc) noexcept {
    if(SeatRider(seat)==Rider::player || AiGunner(v,seat))return false;
    return npc || IsAnyPlayer(At<const unsigned char*>(seat,kSeatRider));
}
void __fastcall PullHook(unsigned char* holder) {
    const auto ctrl=At<const unsigned char*>(holder,kHolderCtrl);
    if(!ctrl || At<std::int32_t>(ctrl,8)==0)return;
    unsigned char* w=At<unsigned char*>(holder,kHolderWeapon);
    const stepfresh::Step step=stepfresh::Now();
    __try {
    if(Cfg().enabled)for(const auto& p:picks) {
        if(!Cfg().stockStores && !p.nativeControl)continue;
        if(!p.redirects || !stepfresh::Fresh(p.seen,step,kPickFreshSteps) || !Readable(p.ref.obj,kSelfCtrl+8) || !p.ref.Is(p.ref.obj))continue;
        const auto v=static_cast<unsigned char*>(const_cast<void*>(p.ref.obj));
        if(p.seat>=SeatCount(v) || v[kDead])continue;
        const auto seat=SeatAt(v,p.seat);
        // The seat's pull is this pick's: this machine's player, its NPC gunner, or (a remote pick) the rider another
        // machine runs there, its player (IsAnyPlayer) or its NPC, while this machine runs neither.
        // A native pull may precede PayloadFrame after a handover. The
        // old redirect is no longer the current rider's choice.
        if(p.remote && (!InSession() || pickGatesRoom!=plugin_net::RoomGeneration() ||
                        p.controller!=object_net::SeatController(v,p.seat)))continue;
        if(p.remote ? !RemoteSeat(v,seat,p.npc) : p.npc ? !AiGunner(v,seat) : SeatRider(seat)!=Rider::player)continue;
        const auto list=At<unsigned char* const*>(seat,kSeatWeapons);
        const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
        for(int k=0;k<p.redirects;++k)if(p.from[k]==w) {
            const auto target=p.to[k];
            if(!target)return; // another native source already owns this single-barrel store
            bool installed=false;
            if(count<=16 && Readable(list,count*8))for(std::uint64_t i=0;i<count;++i) {
                if(!Readable(list[i],kHolderWeapon+8))continue;
                const auto targetCtrl=At<const unsigned char*>(list[i],kHolderCtrl);
                if(Readable(targetCtrl,12) && At<std::int32_t>(targetCtrl,8)>0 && At<unsigned char*>(list[i],kHolderWeapon)==target)installed=true;
            }
            if(installed && !Spent(target))w=target;
            else return; // a removed/expired selected barrel never falls through to a stock shot
            break;
        }
    }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return; }
    if(Readable(w,kWeaponTrigger+1))w[kWeaponTrigger]=1;
}
constexpr unsigned kPull=0x62C000;
const unsigned char kPullCode[]={0x48,0x8B,0x41,0x08,0x48,0x85,0xC0,0x74,0x11,0x83,0x78,0x08,0x00,0x74,0x0B,0x48,0x8B,0x41,0x10,
                                 0xC6,0x80,0x39,0x01,0x00,0x00,0x01,0xC3};
bool pullOk=false;

// Linked stores share one switch choice while retaining their own native muzzle and firing lifecycle.
bool SamePayloadGroup(const unsigned char* a,const unsigned char* b) noexcept {
    if(a==b)return true;
    const auto sa=StoreOf(a),sb=StoreOf(b);
    return sa && sb && sa->group!=0 && sa->group==sb->group;
}
bool GroupSpent(int choice,unsigned char* const* ws,const PayloadReadout& r) noexcept {
    for(int i=0;i<r.count;++i)if(SamePayloadGroup(ws[choice],ws[i]) && !Spent(ws[i]))return false;
    return true;
}
bool NativeAlternates(unsigned char* const* ws,const int* stock,int count) noexcept {
    for(int i=0;i<count;++i) {const auto spec=StoreOf(ws[stock[i]]);if(spec && spec->nativeControl)return true;}
    return false;
}
std::int64_t NativeHolderIndex(unsigned char* v,unsigned seat,const unsigned char* weapon) noexcept {
    const auto s=SeatAt(v,seat);
    const auto list=At<unsigned char* const*>(s,kSeatWeapons);
    const auto count=At<std::uint64_t>(s,kSeatWeaponCount);
    if(count<=16 && Readable(list,count*8))for(std::uint64_t i=0;i<count;++i)
        if(Readable(list[i],kHolderWeapon+8) && At<const unsigned char*>(list[i],kHolderWeapon)==weapon)return HolderIndex(v,list[i]);
    return -1;
}
void RedirectPayload(unsigned char* v,unsigned seat,Pick& p,unsigned char* const* ws,const PayloadReadout& r,
                     const int* stock,int count,int choice) noexcept;

// --- Online: a seat's pick to the vehicle's copies (seat_net.h Pick). The machine that runs the seat sends it; every
// other one lands that seat's pulls on the same weapon (ApplyRemotePicks -> PullHook). ---
// The room owns both halves of this cache. Forget a prior publication
// before it can suppress the new room's first one, and retire old redirects
// even if the new room has not sent any picks. Keep this player's selections.
void SyncPickRoom() noexcept {
    const auto room=plugin_net::RoomGeneration();
    if(room==pickGatesRoom)return;
    for(auto& p:picks)if(p.remote)p=Pick{};
    for(auto& r:remotes)r=RemotePick{};
    for(auto& x:sentPicks)x=SentPick{};
    pickGates.Reset();pickGatesRoom=room;
}
// Send the pick of seat `seat` (`weapon`, null none) this machine runs, when it changed or is due again.
void SendPick(unsigned char* v,unsigned seat,const unsigned char* weapon,bool npc) noexcept {
    if(!pickNetOk || !object_net::Replicated(InSession(),At<std::uint16_t>(v,0x128)))return;
    SyncPickRoom();
    object_net::ChainVehicle(v);   // this class hears its copies' picks too
    const ULONGLONG now=GameMs();
    SentPick* slot=nullptr;
    for(auto& x:sentPicks) {
        if(x.ref.Is(v) && x.seat==seat){slot=&x;break;}
        if(!slot && (!x.ref || !x.ref.Is(x.ref.obj) || now-x.at>seat_net::kPickStaleMs*4))slot=&x;
    }
    if(!slot)return;
    if(!slot->ref.Is(v) || slot->seat!=seat)*slot=SentPick{ObjRef::Of(v),seat,-2,0};
    const std::int64_t index=weapon ? NativeHolderIndex(v,seat,weapon) : -1;
    const std::int32_t holder=index>=0 && index<static_cast<std::int64_t>(seat_net::kMostHolders) ? static_cast<std::int32_t>(index) : -1;
    if(!seat_net::PickDue(holder!=slot->holder,now,slot->at))return;
    seat_net::Pick m;
    m.seat=seat;m.holder=holder;m.flags=npc ? seat_net::kNpc : 0;m.head.controller=object_net::SeatController(v,seat);
    if(!object_net::Stamp(&m,sizeof(m)) || !seat_net::Valid(m))return;
    if(object_net::Send(v,&m,sizeof(m))){slot->holder=holder;slot->at=now;}
}
// A pick from another machine (game thread). Admitted for a seat this machine does not run itself, in the control epoch
// this machine sees there (the rider's ReferenceId, -1 an NPC or none), newer than that sender's last.
void PickReceived(unsigned char* v,const void* block,std::size_t size) noexcept {
    seat_net::Pick m;
    if(!pickNetOk || !Cfg().enabled || !InSession() || !seat_net::Decode(block,size,m))return;
    __try {
        if(!Readable(v,kSeatCount+8) || v[kDead] || m.seat>=SeatCount(v))return;
        const unsigned char* const seat=SeatAt(v,m.seat);
        const bool here=SeatRider(seat)==Rider::player || AiGunner(v,seat);
        const ULONGLONG now=GameMs();
        SyncPickRoom();
        RemotePick* slot=nullptr;
        for(auto& r:remotes) {
            if(r.ref.Is(v) && r.seat==m.seat){slot=&r;break;}
            if(!slot && (!r.ref || !r.ref.Is(r.ref.obj) || now-r.at>seat_net::kPickStaleMs*4))slot=&r;
        }
        if(!slot)return;
        const ObjRef ref=ObjRef::Of(v);
        auto* const gate=pickGates.For({ref.obj,ref.ctrl,m.seat},[](const void* obj,const void* ctrl) noexcept {
            return Readable(obj,kSelfCtrl+8) && ObjRef{obj,ctrl}.Is(obj);
        });
        if(!gate || !gate->Admit(m.head,InSession(),here,object_net::SeatController(v,m.seat)))return;
        if(!slot->ref.Is(v) || slot->seat!=m.seat){*slot=RemotePick{};slot->ref=ref;slot->seat=m.seat;slot->holder=-1;}
        slot->controller=m.head.controller;slot->holder=m.holder;slot->npc=(m.flags&seat_net::kNpc)!=0;slot->at=now;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}
// The remote picks of `v` as redirects of its seats' picks (each frame: PullHook takes only fresh ones). A seat this
// machine now runs, a pick not refreshed for kPickStaleMs, a session left: the record is dropped.
void ApplyRemotePicks(unsigned char* v) noexcept {
    SyncPickRoom();
    const ULONGLONG ms=GameMs();
    const bool session=InSession();
    for(auto& r:remotes) {
        if(!r.ref.Is(v))continue;
        if(!session || ms-r.at>seat_net::kPickStaleMs || r.seat>=SeatCount(v) ||
           !RemoteSeat(v,SeatAt(v,r.seat),r.npc) || r.controller!=object_net::SeatController(v,r.seat)) {
            // Local takeover or a new rider invalidates the choice, not
            // the same room's sender watermark. Old packets stay old.
            for(auto& p:picks)if(p.remote && p.ref.Is(v) && p.seat==r.seat)p=Pick{};
            r=RemotePick{};continue;
        }
        Pick* const p=PickFor(v,r.seat,stepfresh::Now());
        if(!p)continue;
        p->controller=r.controller;p->remote=true;p->npc=r.npc;p->seen=stepfresh::Now();p->redirects=0;p->weapon=nullptr;p->secondary=nullptr;p->nativeControl=false;
        if(r.holder<0)continue;
        PayloadReadout pr{};unsigned char* ws[kMostPayload]{};
        pr.count=ReadSeat(v,r.seat,ClassOf(v),ws,pr,!r.npc);
        // As NpcPayloadSelect: the coax and the intrinsic secondary are never the primary's pick.
        if(r.npc)for(int i=0;i<pr.count;++i)if(pr.entry[i].coax || pr.entry[i].key)pr.entry[i].fire=PayloadFire::other;
        int choice=-1;
        for(int i=0;i<pr.count;++i)if(NativeHolderIndex(v,r.seat,ws[i])==r.holder){choice=i;break;}
        if(choice<0 || pr.entry[choice].key)continue;   // a pick only ever names the primary's weapon
        PayloadFire ride=PayloadFire::primary;   // the stores ride the seat's secondary when a stock weapon is on it (Switch)
        for(int i=0;i<pr.count;++i)if(SwitchSecondary(ClassOf(v),ws[i],pr.entry[i]))ride=PayloadFire::secondary;
        int stock[kMostPayload],count=0;
        for(int i=0;i<pr.count;++i)if(pr.entry[i].fire==ride)stock[count++]=i;
        // As Switch / NpcPayloadPick: the stock pulls are redirected only for a store or among native alternates. The
        // intrinsic secondary makes the pick PullHook's to honour (nativeControl), never a redirect of a stock belt: the
        // BMPT's HE is its native pair, and a redirect of it would map the right barrel's pull to no target (a single
        // mount receives one source, RedirectPayload), dropping it (2026-10-24 review: latches L=1 R=0).
        const bool alternates=NativeAlternates(ws,stock,count);
        p->nativeControl=alternates || HasOwnKeys(pr);
        p->weapon=ws[choice];
        if(pr.entry[choice].fire==PayloadFire::store || alternates)RedirectPayload(v,r.seat,*p,ws,pr,stock,count,choice);
    }
}

void RedirectPayload(unsigned char* v,unsigned seat,Pick& p,unsigned char* const* ws,const PayloadReadout& r,
                     const int* stock,int count,int choice) noexcept {
    const auto spec=StoreOf(ws[choice]);
    for(int k=0;k<count && p.redirects<kMostPayload;++k) {
        unsigned char* target=nullptr;
        if(spec && spec->group) {
            const auto holder=NativeHolderIndex(v,seat,ws[stock[k]]);
            for(int j=0;j<r.count;++j) {
                const auto other=StoreOf(ws[j]);
                if(other && other->group==spec->group && static_cast<std::int64_t>(other->barrel)==holder && !Spent(ws[j])) {
                    target=ws[j];break;
                }
            }
        } else if(k==0)target=ws[choice]; // a single mount receives exactly one native source, never both 603 pulls
        p.from[p.redirects]=ws[stock[k]];p.to[p.redirects]=target;++p.redirects;
    }
}

// The next choice of a cycle (n entries, the current one `at`) with something left in it (`spent(k)`: the k-th has
// nothing left and none coming), else the current one: a press goes round, a spent pick moves on by itself.
template<class SpentFn> int NextChoice(int at,int n,SpentFn spent) noexcept {
    for(int k=1;k<=n;++k) {
        const int next=(at+k)%n;
        if(!spent(next) || k==n)return next;
    }
    return at;
}

// A plugin key held by the seat's player: on the keyboard its virtual key, on a pad all of its XInput bits (as the own
// secondary's switch). Never while the map holds the keys.
bool PlayerKeyHeld(const unsigned char* seat,int vk,int mask) noexcept {
    if(MapHoldsKeys())return false;
    if(At<unsigned char>(seat,kSeatPad)==0)return KeyDown(vk);
    std::uint16_t buttons=0;std::uint8_t lt=0,rt=0;
    return mask>0 && MapPadState(&buttons,&lt,&rt) && (buttons&mask)==mask;
}

// Whether weapon `w` on `v` has a shot of its own now (HasShot: an auto turret's, an NPC crew's own-key weapon or coax):
// a homing one once the game's lock (lockon.cpp, the lock it would fire on) holds a target it may engage
// (NpcWeaponCandidate: an anti-air missile only at an aircraft; the lock forms with no pull, SelfFire below, and a pull
// with none fires nothing); a gun with an enemy in its reach within its cone of its
// muzzle's line and no friend in that line: `target`, or with none (an auto turret) any enemy of the vehicle's. A coax's
// reach is its own, at most kCoaxNpcM (a 7.62 mm's point-target reach), any target; another gun's is NpcWeaponCandidate's.
// It aims nothing: it fires along its holder's bone, which the seat's turret turns.
bool NpcWeaponCandidate(const unsigned char* w,float distance,NpcShotTarget& target,float* rank,
                        blastfrag::Armour targetArmour=blastfrag::Armour::none,int crowdCount=0) noexcept;
struct LaidOn { const unsigned char* v; const unsigned char* w; float muzzle[3],dir[3]; LineBlocked blocked; float cone,reach; bool hit; };
bool Laid(LaidOn& l,const void* object,const float* aim) noexcept {
    const float to[3]={aim[0]-l.muzzle[0],aim[1]-l.muzzle[1],aim[2]-l.muzzle[2]};
    const float d=std::sqrt(to[0]*to[0]+to[1]*to[1]+to[2]*to[2]);
    if(!(d>1.0f))return false;
    // An off-axis target cannot pass. Test the same cone before the floor
    // ray, especially for an unmanned turret walking every enemy.
    if((to[0]*l.dir[0]+to[1]*l.dir[1]+to[2]*l.dir[2])/d<std::cos(l.cone))return false;
    NpcShotTarget candidate{object};
    if(l.reach>0.0f ? d>l.reach : !NpcWeaponCandidate(l.w,d,candidate,nullptr))return false;
    return !(l.blocked && l.blocked(l.muzzle,aim,l.v));
}
void LaidVisit(void* ctx,const void* object,const float* aim) {
    auto& l=*static_cast<LaidOn*>(ctx);
    if(!l.hit && Laid(l,object,aim))l.hit=true;
}
bool HasShot(const unsigned char* v,const unsigned char* w,const void* target,LineBlocked blocked) noexcept {
    if(Spent(w) || At<std::int32_t>(w,kWeaponAmmo)<=0)return false;
    const bool coax=IsCoax(w);   // on the second trigger or a fire key of its own (the Grape's): a coax's reach and cone
    if(!coax && At<std::int32_t>(w,kWeaponLockon)==kHoming) {
        const void* const locked=WeaponLockObject(w);
        if(!locked || !Readable(locked,kPosition+12))return false;
        const auto at=reinterpret_cast<const float*>(static_cast<const unsigned char*>(locked)+kPosition);
        float muzzle[3],dir[3];
        if(!edf::MeanMuzzle(w,64,muzzle,dir))return false;
        const float d=std::sqrt((at[0]-muzzle[0])*(at[0]-muzzle[0])+(at[1]-muzzle[1])*(at[1]-muzzle[1])+(at[2]-muzzle[2])*(at[2]-muzzle[2]));
        NpcShotTarget candidate{locked};
        return NpcWeaponCandidate(w,d,candidate,nullptr);
    }
    float reach=0.0f;
    if(coax) {
        reach=At<float>(w,0x224);
        if(!std::isfinite(reach) || reach<=0.0f || reach>kCoaxNpcM)reach=kCoaxNpcM;
    }
    LaidOn l{v,w,{},{},blocked,coax ? kCoaxCone : kOwnCone,reach,false};
    if(!edf::MeanMuzzle(w,64,l.muzzle,l.dir))return false;
    if(target) {
        if(!Readable(target,kPosition+12))return false;
        const float* p=reinterpret_cast<const float*>(static_cast<const unsigned char*>(target)+kPosition);
        const float aim[3]={p[0],p[1]+0.5f,p[2]};
        return Laid(l,target,aim);
    }
    VisitEnemies(v,&LaidVisit,&l);
    return l.hit;
}
// The one trigger pull of a weapon this plugin fires itself: its latch (weapon +0x139), as a store's pull sets it
// (PullHook); the weapon's own FireInterval paces it. A coax's next round coloured first (CoaxBelt).
bool Pull(unsigned char* w) noexcept {
    if(!Readable(w,kWeaponTrigger+1,true))return false;
    if(IsCoax(w))CoaxBelt(w);
    w[kWeaponTrigger]=1;
    return true;
}
// A weapon the plugin fires by itself (SelfFire: an auto turret, an NPC crew's coax and own-key weapons), as the game's
// Weapon_VehicleShoot runs it (every store and stock vehicle weapon: the stores' missiles are V_506HELI_MISSILE01's, the
// guns the stock vehicle guns'; its update 0x6B3850, its one fire state 0x6B3970):
//  - its lock: the update calls the lock tick 0x6963A0 every frame (0x6B386B), pulled or not (for LockonType 1/2 the tick
//    asks only that the weapon is mounted +0x13E, can fire 0x691040 and is in no burst +0xE18), so a lock forms with no
//    pull (the base update's drop of an unfinished lock, 0x6935EA, reads the flag +0xBF0 that tick sets every frame:
//    the trigger-held tick of docs/re/lockon-re.md §2 is the other weapon classes', 0x69EA7C / 0x69EBF2). Its fire 0x690BB0
//    needs a lock (0x690C3D): a homing one is pulled once WeaponLockObject holds a target (HasShot);
//  - its pull: the fire state shoots on the latch held this frame (+0x13A) when FireBurstCount (+0x370) is 1, else only on
//    its edge (+0x13D, held now and not the frame before: 0x691080), and only when it can fire (0x691040: rounds, no delay
//    +0x144, its cooldown +0xE0C under FLT_EPSILON, +0x145C bit 0 clear). A latch held through its cooldown is one edge: a
//    burst weapon (the X-Morph AAM pods' bursts of 5 and 20, the gunner turrets' bursts) fired once and never again while
//    its target stayed. So it is pulled only on a frame it fires (SelfReady: read before this frame's update, its delay and
//    cooldown as that update leaves them, twin_cadence.h After) and let go between: every shot a fresh edge.
// selfFireOk: those bytes as read (InstallPayload); otherwise nothing fires itself (logged).
constexpr std::size_t kWeaponDelay=0x144,kWeaponBurstLeft=0xE18,kWeaponCooling=0xE0C,kWeaponCoolStep=0xE10,kWeaponFireBlock=0x145C;
bool selfFireOk=false;
bool SelfReady(const unsigned char* w) noexcept {
    if(!Readable(w,kWeaponFireBlock+1))return false;
    if(At<std::int32_t>(w,kWeaponAmmo)<=0 || At<std::int32_t>(w,kWeaponBurstLeft)>0 || At<std::uint32_t>(w,kWeaponDelay)>1)return false;
    const float cooling=At<float>(w,kWeaponCooling),step=At<float>(w,kWeaponCoolStep);
    if(!std::isfinite(cooling) || !std::isfinite(step))return false;
    const float after=cooling-step>0.0f ? cooling-step : 0.0f;   // 0x693A64
    return after<twin::kReady && (At<std::uint8_t>(w,kWeaponFireBlock)&1u)==0;
}
bool SelfFire(const unsigned char* v,const unsigned char* w,const void* target,LineBlocked blocked) noexcept {
    return selfFireOk && SelfReady(w) && HasShot(v,w,target,blocked);
}
constexpr unsigned kShootUpdate=0x6B3850,kShootFireState=0x6B3970,kBaseUpdate=0x6934F0,kLockTick=0x6963A0,kTriggerOf=0x691080,
                   kCanFire=0x691040,kShootFire=0x690BB0,kDelayStep=0x693630;
const unsigned char kTriggerOfCode[]={0x83,0xB9,0x70,0x03,0x00,0x00,0x01,0x7F,0x11,0x80,0xB9,0x43,0x01,0x00,0x00,0x00,0x75,0x08,
                                      0x0F,0xB6,0x81,0x3A,0x01,0x00,0x00,0xC3,0x0F,0xB6,0x81,0x3D,0x01,0x00,0x00,0xC3};
const unsigned char kCanFireCode[]={0x83,0xB9,0xE8,0x0B,0x00,0x00,0x00,0x7E,0x26,0x83,0xB9,0x44,0x01,0x00,0x00,0x00,0x75,0x1D,
                                    0xF3,0x0F,0x10,0x05,0x26,0x59,0x5A,0x01,0x0F,0x2F,0x81,0x0C,0x0E,0x00,0x00,0x76,0x0C,
                                    0xF6,0x81,0x5C,0x14,0x00,0x00,0x01,0x75,0x03,0xB0,0x01,0xC3,0x32,0xC0,0xC3};
const unsigned char kDelayStepCode[]={0x8B,0x86,0x44,0x01,0x00,0x00,0x85,0xC0,0x74,0x08,0xFF,0xC8,0x89,0x86,0x44,0x01,0x00,0x00};
// What a seat's controls ask of its own weapons (ControlOf: not `cycle`) this frame: a player's held controls and auto
// turrets, or an NPC crew's target.
struct SeatIntent {
    bool second=false;                         // the second trigger held: the `second` weapons...
    const unsigned char* secondPick=nullptr;   // ...the round its cycle picked (Switch, NpcSecondarySelect); nullptr any
    bool coax=false;                           // the coax's trigger held (the player's second trigger, FireOf `secondary`)
    bool keys[kFireLastKey+1]{};               // the extra fire keys held
    bool autoOn=false;                         // the auto turrets on: a gunner seat's own turret fires itself on a shot...
    bool unmanned=false;                       // ...only with nobody in its seat (UnmannedTurretsFire): its rider fires it
                                               // on the seat's trigger (kSeatTriggerKey)
    const void* crew=nullptr;                  // an NPC crew's target: its coax and extra-key weapons fire on a shot at it
    LineBlocked blocked=nullptr;
};
// Direct coax and second-trigger inputs use the seat readout. Crew and
// automatic fire take their own live decisions without either of those inputs.
bool FireSeat(const unsigned char* v,Class c,unsigned char* const* ws,int count,const SeatIntent& in,
              const PayloadReadout* readout=nullptr) noexcept {
    bool fired=false;
    for(int i=0;i<count;++i) {
        const Control k=ControlOf(c,ws[i]);
        bool pull=false;
        switch(k.source) {
            case Source::coax:
                pull=Cfg().stockStores && ((in.coax && readout && readout->entry[i].fire==PayloadFire::secondary && !Spent(ws[i])) ||
                                           (in.crew && SelfFire(v,ws[i],in.crew,in.blocked)));
                break;
            case Source::second:   // one launcher's rounds: the round picked alone
                pull=(!in.secondPick || ws[i]==in.secondPick) && in.second && readout && readout->entry[i].rounds>0;
                break;
            case Source::key: {
                // A gunner seat's own turret is its rider's to fire: by itself only with nobody in the seat.
                const bool autoFire=k.autoTurret && in.autoOn && in.unmanned;
                pull=!Spent(ws[i]) && (in.keys[k.key] || (autoFire && SelfFire(v,ws[i],nullptr,in.blocked)) ||
                                       (in.crew && SelfFire(v,ws[i],in.crew,in.blocked)));
                break;
            }
            case Source::cycle: break;
        }
        if(pull && Pull(ws[i]))fired=true;
    }
    return fired;
}

// The auto turrets of `v`'s gunner seats but `seat` (StoreSpec::seat: their own turrets, with nobody in them trained by
// the machine that runs the vehicle): the player's switch (VehicleAutoTurretKey) turns them on and off too.
int SeatAutoTurrets(unsigned char* v,unsigned seat) noexcept {
    const auto holders=At<const unsigned char*>(v,kHolders);
    const auto count=At<std::uint64_t>(v,kHolderCount);
    if(!holders || count>16 || !Readable(holders,count*kHolderStride))return 0;
    int n=0;
    for(std::uint64_t i=0;i<count;++i) {
        const auto* w=At<const unsigned char*>(holders+i*kHolderStride,kHolderWeapon);
        const StoreSpec* spec=w && Readable(w,kWeaponCharge+4) ? StoreOf(w) : nullptr;
        n+=spec && spec->seat && spec->seat!=seat && spec->autoTurret && ClassOf(v)==Class::flak603 ? 1 : 0;
    }
    return n;
}

// The store switch on the player's seat (see the top). `ws` the seat's weapons, `r` their entries. Two cycles: the
// primary's (its native belts and the stores riding it: `p.weapon`) and the intrinsic secondary's (IndependentSecondary:
// `p.secondary`, the BMPT's two Ataka rounds on the V603's otherwise unread second trigger). Both fire at once, each on
// its own trigger, and each has its own switch, whatever was fired last (as War Thunder's: the gun's rounds on their own
// keys, the ATGM its own fire and selection; the user, 2026-10-21: 「学学战雷」): R / LB (PlayerJetSwitchKey; the Car's pad
// X, SwitchButton) goes round the primary's cycle only, VehicleSecondarySwitchKey (T) / VehicleSecondarySwitchButton (the
// d-pad right) the own
// secondary's only; a menu choice (ConsumeChoice) goes to the cycle of the entry chosen. `chosen`: the control a press or
// a menu choice changed (`store` the primary's cycle, the sight following its pick; `secondary` the own secondary's),
// `other` none.
void Switch(unsigned char* v,const unsigned char* seat,Pick& p,unsigned char* const* ws,PayloadReadout& r,
            PayloadFire* chosen) noexcept {
    *chosen=PayloadFire::other;
    const Class c=ClassOf(v);
    PayloadFire ride=PayloadFire::primary;   // the coaxial gun has the secondary to itself: the stores stay on the gun
    for(int i=0;i<r.count;++i)if(SwitchSecondary(c,ws[i],r.entry[i]))ride=PayloadFire::secondary;
    int stock[kMostPayload],ns=0,list[kMostPayload],n=0,own[kMostPayload],no=0;
    for(int i=0;i<r.count;++i)if(r.entry[i].fire==ride && !r.entry[i].key)stock[ns++]=i;
    for(int i=0;i<r.count;++i)if(IndependentSecondary(c,ws[i]))own[no++]=i;
    const bool alternatives=NativeAlternates(ws,stock,ns);
    p.nativeControl=alternatives || no>0;
    if(alternatives)for(int k=0;k<ns;++k)list[n++]=stock[k];
    else if(ns)list[n++]=stock[0]; // a normal native pair remains one trigger group
    for(int i=0;i<r.count;++i)if(Cfg().stockStores && r.entry[i].fire==PayloadFire::store) {
        bool linked=false;
        for(int k=0;k<n;++k)if(SamePayloadGroup(ws[i],ws[list[k]]))linked=true;
        if(!linked)list[n++]=i;
    }
    const bool enabled=Cfg().enabled && pullOk && (Cfg().stockStores || alternatives) && ns>0 && n>=2;
    // The intrinsic secondary is the vehicle's own: managed with the optional stores off too (StockVehicleStores=0).
    const bool ownEnabled=Cfg().enabled && pullOk && no>=2;
    const auto spent=[&](int k) -> bool {
        if(!alternatives && ns && list[k]==stock[0]) {
            for(int j=0;j<ns;++j)if(!Spent(ws[stock[j]]))return false;
            return true;
        }
        return GroupSpent(list[k],ws,r);
    };
    const auto ownSpent=[&](int k) -> bool {return Spent(ws[own[k]]);};
    if(enabled)for(int k=0;k<n;++k)r.entry[list[k]].selectable=!spent(k);
    if(ownEnabled)for(int k=0;k<no;++k)r.entry[own[k]].selectable=!ownSpent(k);
    PublishChoices(v,ws,r);
    const int requested=ConsumeChoice(r);
    const bool keys=At<unsigned char>(seat,kSeatPad)==0;
    // During a map hold follow the physical key only to drain its edge; do not replay it on close.
    const int vk=Cfg().playerJetSwitchKey;
    const bool down=keys ? (MapHoldsKeys() ? vk>0 && (edf::AsyncKey(vk)&0x8000)!=0 : KeyDown(vk)) :
        (At<std::uint16_t>(seat,kSeatButtons)&SwitchButton(c))!=0;
    const bool press=!MapHoldsKeys() && down && !p.held;
    p.held=down;
    // The own secondary's switch: its key on the keyboard, its pad buttons (XInput: the seat button word has no d-pad).
    const int ownVk=Cfg().vehicleSecondarySwitchKey,ownMask=Cfg().vehicleSecondarySwitchButton;
    std::uint16_t padButtons=0;std::uint8_t lt=0,rt=0;
    const bool ownDown=keys ? (MapHoldsKeys() ? ownVk>0 && (edf::AsyncKey(ownVk)&0x8000)!=0 : KeyDown(ownVk)) :
        ownMask>0 && MapPadState(&padButtons,&lt,&rt) && (padButtons&ownMask)==ownMask;
    const bool pressOwn=ownEnabled && !MapHoldsKeys() && ownDown && !p.ownHeld;
    p.ownHeld=ownDown;
    if(!p.listed) {
        p.listed=true;
        for(int k=0;k<n;++k)Log("PAYLOAD v=%p %s %d: %ls (%d rounds)",v,ride==PayloadFire::secondary ? "secondary" : "primary",k,
                                r.entry[list[k]].name,r.entry[list[k]].rounds);
        for(int k=0;k<no;++k)Log("PAYLOAD v=%p own secondary %d: %ls (%d rounds)",v,k,r.entry[own[k]].name,r.entry[own[k]].rounds);
    }
    // --- the intrinsic secondary's cycle ---
    int ownAt=0;
    if(no) {
        for(int k=0;k<no;++k)if(ws[own[k]]==p.secondary)ownAt=k;
        const int was=ownAt;
        int requestedAt=-1;
        for(int k=0;k<no;++k)if(own[k]==requested)requestedAt=k;
        if(ownEnabled && requestedAt>=0){ownAt=requestedAt;*chosen=PayloadFire::secondary;}
        else if(ownEnabled && (pressOwn || ownSpent(ownAt))) {
            ownAt=NextChoice(ownAt,no,ownSpent);
            if(pressOwn) {
                *chosen=PayloadFire::secondary;
                Log("PAYLOAD v=%p secondary picked: %ls (%d rounds)",v,r.entry[own[ownAt]].name,r.entry[own[ownAt]].rounds);
            }
        }
        if(ownAt!=was && p.secondary==ws[own[was]]){ClearWeaponLock(ws[own[was]]);ClearWeaponLock(ws[own[ownAt]]);}
        p.secondary=ws[own[ownAt]];
        r.entry[own[ownAt]].picked=true;
    } else p.secondary=nullptr;
    r.switchButton=SwitchButton(c);r.ownSwitchButton=ownMask;
    if(ownEnabled){r.ownPicked=own[ownAt];r.ownChoices=no;}
    if(!enabled) {
        p.weapon=nullptr;
        if(p.secondary)Lock(p.secondary);
        if(*chosen==PayloadFire::other && Cfg().enabled && pullOk && Cfg().stockStores && ns>0 && n>=2 && press)*chosen=PayloadFire::store;
        return;
    }
    // --- the primary's cycle ---
    int at=0;
    for(int k=0;k<n;++k)if(ws[list[k]]==p.weapon)at=k;
    if(!p.weapon || ws[list[at]]!=p.weapon)at=0;
    int requestedAt=-1;
    for(int k=0;k<n;++k)if(list[k]==requested)requestedAt=k;
    if(requestedAt>=0) {
        if(at!=requestedAt){ClearWeaponLock(ws[list[at]]);ClearWeaponLock(ws[list[requestedAt]]);}
        at=requestedAt;*chosen=PayloadFire::store;
    } else if(press || spent(at)) {
        const int was=at;
        at=NextChoice(at,n,spent);
        if(at!=was){ClearWeaponLock(ws[list[was]]);ClearWeaponLock(ws[list[at]]);}
        if(press){*chosen=PayloadFire::store;Log("PAYLOAD v=%p picked: %ls (%d rounds)",v,r.entry[list[at]].name,r.entry[list[at]].rounds);}
    }
    p.weapon=ws[list[at]];
    for(int i=0;i<r.count;++i)if(SamePayloadGroup(p.weapon,ws[i]))r.entry[i].picked=true;
    r.picked=list[at];r.choices=n;   // the primary's cycle (R / LB); the own secondary's: ownPicked / ownChoices
    if(alternatives || r.entry[list[at]].fire==PayloadFire::store)RedirectPayload(v,p.seat,p,ws,r,stock,ns,list[at]);
    // One lock tone: a homing store the primary picked, else the own secondary's missile.
    const bool primaryHoming=At<std::int32_t>(p.weapon,kWeaponLockon)==kHoming;
    Lock(p.secondary && !primaryHoming ? p.secondary : p.weapon);
}
}  // namespace

void PayloadFrame(unsigned char* v) noexcept {
    if(!Cfg().enabled){ClearRedirect(v);ClearChoiceContext(v);return;}
    if(v[kDead]){ClearRedirect(v);ClearChoiceContext(v);return;}
    if(BodyOf(v)!=PluginBody::none){ClearRedirect(v);if(!choiceContext.aircraft)ClearChoiceContext(v);return;}
    if(pickNetOk) {
        if(object_net::Replicated(InSession(),At<std::uint16_t>(v,0x128)))object_net::ChainVehicle(v);   // this class hears its copies' picks
        ApplyRemotePicks(v);
    }
    const int seat=PlayerSeatOf(v);
    if(seat<0){if(sightPick.vehicle.Is(v))sightPick=SightPick{};ClearChoiceContext(v);AmmoVehicleNetTick(v,0,false,nullptr,0);return;}
    const stepfresh::Step step=stepfresh::Now();
    Pick* const p=PickFor(v,static_cast<unsigned>(seat),step);
    if(!p)return;
    const bool takeover=p->npc || p->remote;
    p->seen=step;p->npc=false;p->remote=false;
    const Class c=ClassOf(v);
    PayloadReadout r{};
    unsigned char* ws[kMostPayload]{};
    r.seat=seat;r.seats=static_cast<int>(SeatCount(v));r.picked=-1;r.ownPicked=-1;
    r.count=ReadSeat(v,static_cast<unsigned>(seat),c,ws,r);
    const unsigned char* const s=SeatAt(v,static_cast<unsigned>(seat));
    r.keys=At<unsigned char>(s,kSeatPad)==0;
    const bool primary=At<float>(s,0x2E4)>=0.8f;
    // The seat's second fire control: the helicopters' RB; the Car has none (+0x2E0 is its throttle, FreeSecondary).
    const bool secondary=(c==Class::heli506 || c==Class::heli409) ? (At<std::uint16_t>(s,kSeatButtons)&0x20)!=0 :
        c!=Class::car && At<float>(s,0x2E0)>=0.8f;
    const bool fresh=!sightPick.vehicle.Is(v) || !sightPick.human.Is(PlayerHuman()) || sightPick.seat!=static_cast<unsigned>(seat) || takeover;
    if(fresh) {
        sightPick={ObjRef::Of(v),ObjRef::Of(PlayerHuman()),static_cast<unsigned>(seat),PayloadFire::primary,primary,secondary};
        p->held=true; // a switch/trigger already held while entering is not a new action
        if(takeover){p->weapon=nullptr;p->secondary=nullptr;}
    }
    p->redirects=0;
    PayloadFire chosen=PayloadFire::other;
    Switch(v,s,*p,ws,r,&chosen);
    // An explicit choice aims what it chose without firing: a primary-cycle choice the picked payload (`store`), an
    // own-secondary choice the secondary (whose group is that one pick: SeatFireWeapons).
    if(chosen!=PayloadFire::other && MapHoldsKeys())sightPick.control=chosen;
    if(!MapHoldsKeys()) {
        // Same-frame trigger edges prefer the primary. Explicit R/LB selection aims the selected payload without firing.
        if(primary && !sightPick.primaryHeld)sightPick.control=PayloadFire::primary;
        else if(secondary && !sightPick.secondaryHeld)sightPick.control=PayloadFire::secondary;
        else if(chosen!=PayloadFire::other)sightPick.control=chosen;
    }
    sightPick.primaryHeld=primary;sightPick.secondaryHeld=secondary;
    // The seat's own weapons (FireSeat), the primary's cycle untouched:
    //  - the coaxial gun while the secondary trigger is held (the stock input of these classes never reads it), so the
    //    gunner keeps a round in the main gun's breech while he hoses infantry;
    //  - the intrinsic secondary (the BMPT's missiles) on its own trigger, only the round picked (Switch: p->secondary);
    //    optional add-on stores off or not, it never redirects a cannon source;
    //  - the extra fire keys, each its one weapon, held at once with the triggers.
    // None of them fires itself: the auto turrets are the other gunner seats' own turrets with nobody in them
    // (UnmannedTurretsFire). Their switch (VehicleAutoTurretKey / -Button) is this player's where this machine runs them
    // (RunsUnmannedTurrets); a gunner seat's own turret with this player in it is theirs to fire (FireSeat).
    for(int i=0;i<r.count;++i)r.entry[i].autoTurret=false;
    if(RunsUnmannedTurrets(v))r.autoTurrets=SeatAutoTurrets(v,static_cast<unsigned>(seat));
    const bool autoDown=r.autoTurrets>0 && PlayerKeyHeld(s,Cfg().vehicleAutoTurretKey,Cfg().vehicleAutoTurretButton);
    if(autoDown && !autoTurretHeld) {
        autoTurretsSet=AutoTurretsOn() ? 0 : 1;
        Log("PAYLOAD v=%p auto turrets %s",v,autoTurretsSet ? "on" : "off");
    }
    autoTurretHeld=autoDown;
    r.autoOn=AutoTurretsOn();
    {
        static bool fuzeKeyHeld=false;
        unsigned char* sightGroup[8]{};
        const int sightCount=PayloadSightWeapons(v,static_cast<unsigned>(seat),sightGroup,8);
        unsigned char* const sightW=sightCount>0 ? sightGroup[0] : PayloadSightPicked(v,static_cast<unsigned>(seat));
        const bool is505=c==Class::tank505;
        const bool fuzeDown=sightW && PlayerKeyHeld(s,Cfg().ammoFuzeKey,Cfg().ammoFuzeButton);
        if(fuzeDown && !fuzeKeyHeld && !fresh) {
            if(sightCount>0)AmmoCycleWeaponGroupFuze(v,static_cast<unsigned>(seat),sightGroup,sightCount);
            else AmmoCycleWeaponFuze(v,static_cast<unsigned>(seat),sightW);
        }
        fuzeKeyHeld=fuzeDown || fresh;
        r.fuzeTag[0]=0;
        if(sightW)AmmoWeaponFuzeTag(sightW,is505,r.fuzeTag,_countof(r.fuzeTag));
        AmmoVehicleNetTick(v,static_cast<unsigned>(seat),true,ws,r.count);
    }
    SeatIntent in{};
    in.second=in.coax=secondary && !MapHoldsKeys();
    in.keys[kSeatTriggerKey]=primary && !MapHoldsKeys();   // a gunner seat's own weapons (ControlOf)
    in.secondPick=p->secondary;
    for(unsigned char k=kSecondTriggerKey+1;k<=kFireLastKey;++k)in.keys[k]=PlayerKeyHeld(s,FireKeyVk(k),FireKeyButton(k));
    in.blocked=&FriendInLine;
    FireSeat(v,c,ws,r.count,in,&r);
    latest=r;latestStep=step;PublishSelectableSnapshot(r);
    if(r.choices>=2 || p->weapon)SendPick(v,static_cast<unsigned>(seat),p->weapon,false);   // this seat's pick to its copies
}

namespace {
bool NpcWeaponCandidate(const unsigned char* w,float distance,NpcShotTarget& target,float* rank,
                        blastfrag::Armour targetArmour,int crowdCount) noexcept {
    if(!(At<float>(w,0x89C)>0.0f))return false; // healers never target enemies
    float muzzle[3],dir[3];RoundModel m{};
    if(!edf::MeanMuzzle(w,64,muzzle,dir) || !ReadRound(w,&m) || m.kind==RoundKind::none)return false;
    // Native NPC engagement reach. Guided stores also need a reachable lock; an
    // accelerating rocket must not be limited to its initial speed times lifetime.
    float reach=At<float>(w,0x224);
    if(!std::isfinite(reach) || reach<=0.0f)return false;
    if(m.kind==RoundKind::homing) {
        const float lockReach=At<float>(w,0x6D0);
        if(!std::isfinite(lockReach) || lockReach<=0.0f)return false;
        reach=std::fmin(reach,lockReach);
    } else if(m.kind==RoundKind::arc) {
        if(!std::isfinite(m.speed) || m.speed<=0.0f || m.alive<=0)return false;
        reach=std::fmin(reach,m.speed*static_cast<float>(m.alive));
    }
    if(!std::isfinite(reach) || reach<distance)return false;
    // No splash dead zone: a vehicle round's blast hurts only what is hostile to its team (the IndirectFireUnit's
    // +0xD0, docs/re/carrier-laser-re.md; online_authority.h SparesRide), so the vehicle and its side are never in it.
    // A 2x-blast veto kept the Titan's main cannon (30 m) silent against everything inside 60 m (2026-10-10).
    const float blast=At<float>(w,0x8B0);
    if(!std::isfinite(blast))return false;
    const StoreSpec* const spec=StoreOf(w);
    if(spec && (spec->role==StoreRole::ground || spec->role==StoreRole::bomb || spec->role==StoreRole::rocket) &&
       target.Airborne())return false;
    if(spec && spec->role==StoreRole::air && !target.Airborne())return false;
    // A catalogued gun round (StoreRole::gun, vcobjects.Shell) is a direct-fire round whatever class carries it: the
    // flak's proximity HE flies the stock grenade class (rounds.cpp calls it lobbed) and is meant for aircraft.
    const bool lobbed=m.lobbed && !(spec && spec->role==StoreRole::gun);
    if(lobbed && target.Airborne())return false;   // a lobbed round cannot meet an aircraft
    if(!rank)return true; // eligibility-only callers still run every rejection test above
    const bool airborne=target.Airborne();
    const edf::GunRole role=edf::RoleOf(At<std::int32_t>(w,edf::kWeaponMark));   // EDF6AutoTurret's table too
    // Score using ammo ballistics when active and target armour is known; fallback to the legacy blast-bias rank.
    if(AmmoBallisticsActive()) {
        const ammo::Profile prof=AmmoProfileOfWeapon(w);
        const int pref=role.prefer==edf::Prefer::ground ? 1 : (role.prefer==edf::Prefer::air ? -1 : 0);
        *rank=ammo::NpcAmmoScore(prof,targetArmour,distance,airborne,crowdCount,m.kind==RoundKind::homing,blast,pref);
        return true;
    }
    // Guided fire at long range, direct fire close up, splash against ground targets.
    *rank=m.kind==RoundKind::homing ? (distance>150.0f ? 4.0f : 2.0f) : airborne ? 3.0f : blast>0.0f ? 3.5f : 2.5f;
    // A gun's preferred side (EDF6AutoTurret's role table) ranks it, never forbids it: the Kepler's flak guns are its
    // only guns, and a veto against ground targets kept its NPC driver from ever firing (2026-10-10).
    if((airborne && role.prefer==edf::Prefer::ground) || (!airborne && role.prefer==edf::Prefer::air))*rank-=2.0f;
    return true;
}
} // namespace

// Select only loaded weapons already attached to this seat. The native caller owns
// aiming/firing; no shot or weapon object is fabricated here.
bool NpcShotTarget::Airborne() noexcept {
    if(!measured){airborne=object && GunnerAirTarget(object);measured=true;}
    return airborne;
}

namespace {
unsigned char* NpcPayloadPick(unsigned char* v,unsigned seat,float distance,NpcShotTarget& target,PayloadFire* fire,
                              const float* targetAt) noexcept {
    if(fire)*fire=PayloadFire::other;
    if(!pullOk || !Cfg().enabled || !Cfg().npcGunners || !v || v[kDead] ||
       BodyOf(v)!=PluginBody::none || seat>=SeatCount(v))return nullptr;
    const auto s=SeatAt(v,seat);
    if(!AiGunner(v,s))return nullptr;
    // The second trigger is evaluated after the native seat aim. Preserve
    // its view of the target before that call, even with a lone primary.
    const Class c=ClassOf(v);
    if(CanAimSecondary(c))target.Airborne();
    Pick* const p=PickFor(v,seat,stepfresh::Now());
    if(!p)return nullptr;
    const auto previous=p->remote ? nullptr : p->weapon;
    p->seen=stepfresh::Now();p->npc=true;p->remote=false;p->nativeControl=NativePayloadControl(v,seat);p->redirects=0;p->weapon=nullptr;p->secondary=nullptr;
    if(!std::isfinite(distance) || distance<=0.0f)return nullptr;
    PayloadReadout r{};unsigned char* ws[kMostPayload]{};
    r.count=ReadSeat(v,seat,c,ws,r,false);
    if(!Cfg().stockStores) {
        bool native=false;
        for(int i=0;i<r.count;++i) {const auto spec=StoreOf(ws[i]);native=native || (spec && spec->nativeControl);}
        if(!native && !HasOwnKeys(r))return nullptr;
    }
    // The weapons on their own keys are planned alongside the main gun, never selected in its place.
    for(int i=0;i<r.count;++i)if(r.entry[i].coax || r.entry[i].key)r.entry[i].fire=PayloadFire::other;
    PayloadFire ride=PayloadFire::primary;
    for(int i=0;i<r.count;++i)if(r.entry[i].fire==PayloadFire::secondary)ride=PayloadFire::secondary;
    int usableChoices=0;
    for(int i=0;i<r.count;++i)
        if(r.entry[i].fire!=PayloadFire::other && r.entry[i].rounds>0 && (Cfg().stockStores || r.entry[i].fire!=PayloadFire::store))++usableChoices;
    // Every eligible round beats the -1 sentinel. NpcAmmoScore bottoms
    // out at 2 - 0.8 - 2 = -0.8; the stock ranking at 2 - 2 = 0.
    // A lone candidate never needs a profile, armour read or comparison.
    const bool compare=usableChoices>=2;
    const auto targetArmour=(compare && target.object && AmmoBallisticsActive()) ?
        blastfrag::ClassifyTarget(target.object) : blastfrag::Armour::none;
    const int crowd=(compare && targetAt && !target.Airborne() && AmmoBallisticsActive()) ?
        AmmoCountNearbyEnemies(targetAt,At<std::int32_t>(v,kTeam),10.0f) : 0;
    int best=-1;float score=-1.0f;
    for(int i=0;i<r.count;++i) {
        if(r.entry[i].fire==PayloadFire::other || r.entry[i].rounds<=0 || (!Cfg().stockStores && r.entry[i].fire==PayloadFire::store))continue;
        float rank=0.0f;
        if(!NpcWeaponCandidate(ws[i],distance,target,compare ? &rank : nullptr,targetArmour,crowd))continue;
        if(targetAt && tactical::BlastAmongFriendsAt(v,At<std::int32_t>(v,kTeam),ws[i],targetAt))continue;
        if(!compare){best=i;break;}
        if(ws[i]==previous)rank+=0.1f;
        if(rank>score){score=rank;best=i;}
    }
    if(best<0)return nullptr;
    p->weapon=ws[best];
    int stock[kMostPayload],count=0;
    for(int i=0;i<r.count;++i)if(r.entry[i].fire==ride)stock[count++]=i;
    const bool alternates=NativeAlternates(ws,stock,count);
    p->nativeControl=alternates || HasOwnKeys(r);
    if(r.entry[best].fire==PayloadFire::store || alternates)
        RedirectPayload(v,seat,*p,ws,r,stock,count,best);
    if(r.entry[best].fire==PayloadFire::store && !p->redirects){p->weapon=nullptr;return nullptr;}
    if(previous && previous!=p->weapon && Readable(previous,kWeaponCharge+4))ClearWeaponLock(previous);
    if(fire)*fire=r.entry[best].fire==PayloadFire::store ? ride : r.entry[best].fire;
    return p->weapon;
}
}  // namespace

// The NPC gunner's pick runs on the machine that runs the gunner (AiGunner: the host's NPC, IsOnlineAuthority); that
// machine sends it to the vehicle's copies (SendPick), so their pulls land on the same weapon.
unsigned char* NpcPayloadSelect(unsigned char* v,unsigned seat,float distance,bool airborne,PayloadFire* fire,
                                const float* targetAt,const void* target) noexcept {
    NpcShotTarget current{target,airborne,true};
    return NpcPayloadSelect(v,seat,distance,current,fire,targetAt);
}
unsigned char* NpcPayloadSelect(unsigned char* v,unsigned seat,float distance,NpcShotTarget& target,
                                PayloadFire* fire,const float* targetAt) noexcept {
    unsigned char* const picked=NpcPayloadPick(v,seat,distance,target,fire,targetAt);
    __try {
        if(pickNetOk && v && !v[kDead] && seat<SeatCount(v) && AiGunner(v,SeatAt(v,seat)))SendPick(v,seat,picked,true);
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return picked;
}

unsigned char* NpcSecondarySelect(unsigned char* v,unsigned seat,float distance,bool airborne) noexcept {
    NpcShotTarget current{nullptr,airborne,true};
    return NpcSecondarySelect(v,seat,distance,current);
}
unsigned char* NpcSecondarySelect(unsigned char* v,unsigned seat,float distance,NpcShotTarget& target) noexcept {
    if(!pullOk || !Cfg().enabled || !Cfg().npcGunners || !v || v[kDead] || BodyOf(v)!=PluginBody::none ||
       seat>=SeatCount(v) || !AiGunner(v,SeatAt(v,seat)) || !std::isfinite(distance) || distance<=0.0f)return nullptr;
    unsigned char* ws[kMostPayload]{};
    const Class c=ClassOf(v);
    // Even an unsupported vehicle must forget the preceding intent. Skip
    // only the holder scan, not the authority, freshness or pick update.
    const int count=CanAimSecondary(c) ? ReadWeapons(v,seat,ws) : 0;
    Pick* const p=PickFor(v,seat,stepfresh::Now());
    const unsigned char* const previous=p && p->npc && !p->remote ? p->secondary : nullptr;
    unsigned char* best=nullptr;float score=-1.0f;
    for(int i=0;i<count;++i) {
        if(!IndependentSecondary(c,ws[i]) || At<std::int32_t>(ws[i],kWeaponAmmo)<=0)continue;
        float rank=0.0f;
        if(!NpcWeaponCandidate(ws[i],distance,target,&rank))continue;
        if(ws[i]==previous)rank+=0.1f;   // stay on the round already locking
        if(rank>score){best=ws[i];score=rank;}
    }
    if(p && p->npc && !p->remote){p->seen=stepfresh::Now();p->secondary=best;}
    return best;
}

bool FireIndependentSecondary(unsigned char* v,unsigned seat,const unsigned char* expectedWeapon) noexcept {
    __try {
        if(!pullOk || !Cfg().enabled || !v || v[kDead] || BodyOf(v)!=PluginBody::none || seat>=SeatCount(v))return false;
        const auto s=SeatAt(v,seat);
        const bool local=SeatRider(s)==Rider::player && At<const void*>(s,kSeatRider)==PlayerHuman();
        if((local && MapHoldsKeys()) || (!local && !AiGunner(v,s)) || !(At<float>(s,0x2E0)>=0.8f))return false;
        PayloadReadout r{};unsigned char* ws[kMostPayload]{};
        const Class c=ClassOf(v);r.count=ReadSeat(v,seat,c,ws,r,local);
        SeatIntent in{};
        in.second=true;in.secondPick=expectedWeapon;
        return FireSeat(v,c,ws,r.count,in,&r);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool NpcOwnWeaponsFire(unsigned char* v,unsigned seat,const void* target,LineBlocked blocked) noexcept {
    __try {
        if(!pullOk || !Cfg().enabled || !Cfg().npcGunners || !v || v[kDead] || !target || BodyOf(v)!=PluginBody::none ||
           seat>=SeatCount(v) || !AiGunner(v,SeatAt(v,seat)) || !Readable(target,kPosition+12))return false;
        unsigned char* ws[kMostPayload]{};
        const Class c=ClassOf(v);
        const int count=ReadWeapons(v,seat,ws);
        SeatIntent in{};
        in.crew=target;in.blocked=blocked;
        return FireSeat(v,c,ws,count,in);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool UnmannedTurretsFire(unsigned char* v,unsigned seat) noexcept {
    __try {
        if(!pullOk || !Cfg().enabled || !v || v[kDead] || BodyOf(v)!=PluginBody::none || seat>=SeatCount(v))return false;
        if(SeatRider(SeatAt(v,seat))!=Rider::none)return false;   // a dummy rider is an NPC gunner's (AiGunner)
        if(!RunsUnmannedTurrets(v))return false;   // another machine runs them (seat 0's player's, or the authority)
        unsigned char* ws[kMostPayload]{};
        const Class c=ClassOf(v);
        const int count=ReadWeapons(v,seat,ws);
        SeatIntent in{};
        in.autoOn=true;in.unmanned=true;in.blocked=&FriendInLine;
        return FireSeat(v,c,ws,count,in);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool RunsUnmannedTurrets(unsigned char* v) noexcept {
    __try {
        if(!v || !Readable(v,kSeatCount+8))return false;
        if(!SeatCount(v))return IsOnlineAuthority(v);
        const unsigned char* seat=SeatAt(v,0);
        const Rider rider=SeatRider(seat);
        if(rider==Rider::player)return At<const void*>(seat,kSeatRider)==PlayerHuman();
        if(rider!=Rider::none)return AiGunner(v,seat);
        return IsOnlineAuthority(v);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool VehicleAutoTurretsOn(const unsigned char* v) noexcept {
    __try {
        if(!v || !Readable(v,kSeatCount+8))return true;
        for(unsigned i=0;i<SeatCount(v);++i) {
            const unsigned char* seat=SeatAt(const_cast<unsigned char*>(v),i);
            if(SeatRider(seat)==Rider::player && At<const void*>(seat,kSeatRider)==PlayerHuman())return AutoTurretsOn();
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return true;
}

// --- Twin barrels in turn (twin_cadence.h). The weapon fields the cadence reads, as the shot and the weapon update use
// them: +0x139 the trigger latch (0x6935B1 reads and clears it, after every vehicle's input: the pull 0x62C000 sets it,
// so do the coax and the own secondary above), +0x36C FireInterval and +0xE0C the cooldown it sets at a shot
// (0x6981E0 / 0x6981F7), counted down by +0xE10 to FLT_EPSILON by the update (0x693A58..0x693A95). twinOk: those bytes.
constexpr std::size_t kWeaponInterval=0x36C,kWeaponCooldown=0xE0C,kWeaponCooldownStep=0xE10;
constexpr unsigned kShotIntervalAt=0x6981E0,kShotCooldownAt=0x6981F7,kCooldownStepAt=0x693A58,kLatchReadAt=0x6935B1;
const unsigned char kShotIntervalCode[]={0x41,0x8B,0x87,0x6C,0x03,0x00,0x00};             // mov eax,[r15+0x36C]
const unsigned char kShotCooldownCode[]={0xF3,0x41,0x0F,0x11,0x87,0x0C,0x0E,0x00,0x00};   // movss [r15+0xE0C],xmm0
// lea r15,[rsi+0xE0C]; movss xmm0,[r15]; subss xmm0,[rsi+0xE10]
const unsigned char kCooldownStepCode[]={0x4C,0x8D,0xBE,0x0C,0x0E,0x00,0x00,0xF3,0x41,0x0F,0x10,0x07,0xF3,0x0F,0x5C,0x86,0x10,0x0E,0x00,0x00};
const unsigned char kLatchReadCode[]={0x44,0x88,0xAE,0x39,0x01,0x00,0x00};               // mov [rsi+0x139],r13b
bool twinOk=false;

void TwinBarrelFrame(unsigned char* v) noexcept {
    if(!twinOk || !Cfg().enabled)return;
    __try {
        if(!v || v[kDead] || BodyOf(v)!=PluginBody::none)return;
        const auto holders=At<unsigned char*>(v,kHolders);
        const auto count=At<std::uint64_t>(v,kHolderCount);
        if(!holders || !count || count>16 || !Readable(holders,count*kHolderStride))return;
        twin::Barrel b[16]{};unsigned char* w[16]{};int n=0;
        for(std::uint64_t i=0;i<count;++i) {
            const unsigned char* const h=holders+i*kHolderStride;
            const auto ctrl=At<const unsigned char*>(h,kHolderCtrl);
            if(!Readable(ctrl,12) || At<std::int32_t>(ctrl,8)<=0)continue;
            unsigned char* const weapon=At<unsigned char*>(h,kHolderWeapon);
            if(!Readable(weapon,kWeaponCooldownStep+4,true))continue;
            const unsigned pair=TwinPairOf(weapon);
            if(!pair)continue;
            b[n]={pair,static_cast<int>(i),weapon[kWeaponTrigger]!=0,At<float>(weapon,kWeaponCooldown),
                  At<float>(weapon,kWeaponCooldownStep),At<std::int32_t>(weapon,kWeaponInterval),At<std::int32_t>(weapon,kWeaponAmmo)};
            w[n++]=weapon;
        }
        const std::uint32_t held=twin::Withheld(b,n);
        for(int i=0;i<n;++i)if((held>>i)&1u)w[i][kWeaponTrigger]=0;
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
}

bool PlayerPayload(PayloadReadout* out) noexcept {
    if(!stepfresh::Fresh(latestStep))return false;
    *out=latest;
    return true;
}

bool RequestPayloadSelection(std::uint64_t token,int seat,int entry) noexcept {
    if(!token || seat<0 || entry<0 || entry>=kMostPayload)return false;
    const stepfresh::Step now=stepfresh::Now();
    AcquireSRWLockExclusive(&choiceLock);
    const bool valid=token==choicePublication.token && seat==choicePublication.seat && entry<choicePublication.count &&
        choicePublication.selectable[entry] && stepfresh::Fresh(choicePublication.at,now,stepfresh::kEveryStep);
    if(valid)choiceRequest=ChoiceRequest{token,seat,entry,now};
    ReleaseSRWLockExclusive(&choiceLock);
    return valid;
}

bool PlayerSelectablePayload(PayloadReadout* out) noexcept {
    if(!out)return false;
    AcquireSRWLockShared(&choiceLock);
    const bool fresh=stepfresh::Fresh(selectableAt);
    if(fresh)*out=selectableLatest;
    ReleaseSRWLockShared(&choiceLock);
    return fresh;
}

void ForgetAircraftPayload(const void* vehicle) noexcept {
    if(choiceContext.aircraft)ClearChoiceContext(vehicle);
}
int AircraftPayloadChoice(unsigned char* v,const Store* stores,int count,int picked) noexcept {
    if(!Cfg().enabled || !Cfg().playerJet || !v || v[kDead] || SeatCount(v)==0 || count<=0 || count>kMostPayload || !stores ||
       SeatRider(SeatAt(v,0))!=Rider::player || At<const void*>(SeatAt(v,0),kSeatRider)!=PlayerHuman()) {
        ForgetAircraftPayload(v);return -1;
    }
    PayloadReadout r{};r.seat=0;r.seats=static_cast<int>(SeatCount(v));r.count=count;r.picked=picked;r.ownPicked=-1;
    r.keys=At<unsigned char>(SeatAt(v,0),kSeatPad)==0;r.switchButton=kButtonLB;
    unsigned char* ws[kMostPayload]{};
    const auto holders=At<unsigned char* const*>(SeatAt(v,0),kSeatWeapons);
    const auto n=At<std::uint64_t>(SeatAt(v,0),kSeatWeaponCount);
    for(int i=0;i<count;++i) {
        const auto& st=stores[i];auto& e=r.entry[i];ws[i]=st.weapon;e.fire=PayloadFire::store;e.picked=i==picked;
        if(st.spec && st.spec->name)_snwprintf_s(e.name,_countof(e.name),_TRUNCATE,L"%hs",st.spec->name);
        e.rounds=st.ammo>0 ? st.ammo : 0;e.capacity=e.rounds;e.ready=e.rounds>0 ? 1.0f : 0.0f;
        e.homing=st.spec && (st.spec->role==StoreRole::air || st.spec->role==StoreRole::ground);
        bool installed=false;
        if(st.weapon && n<=16 && Readable(holders,n*8))for(std::uint64_t h=0;h<n;++h) {
            if(!Readable(holders[h],kHolderWeapon+8) || At<unsigned char*>(holders[h],kHolderWeapon)!=st.weapon)continue;
            const auto ctrl=At<const void*>(holders[h],kHolderCtrl);
            installed=Readable(ctrl,12) && At<int>(ctrl,8)>0;break;
        }
        // Spec identity and native ammo are re-read, rather than trusting a cached Store readout.
        if(installed && Readable(st.weapon,kWeaponAmmo+4) && StoreOf(st.weapon)==st.spec && st.spec) {
            const auto rounds=At<std::int32_t>(st.weapon,kWeaponAmmo),capacity=At<std::int32_t>(st.weapon,kWeaponCapacity);
            e.rounds=rounds>0 ? rounds : 0;e.capacity=capacity>0 ? capacity : 0;e.ready=e.rounds>0 ? 1.0f : 0.0f;
            e.selectable=count>1 && e.rounds>0;
        }
        if(e.selectable)++r.choices;
    }
    PublishChoices(v,ws,r,true,stores);
    const int chosen=ConsumeChoice(r);
    if(chosen>=0){r.picked=chosen;for(int i=0;i<count;++i)r.entry[i].picked=i==chosen;}
    PublishSelectableSnapshot(r);
    return chosen;
}

void PumpPayloadUi(unsigned char* human) noexcept {
    if(!MapHoldsKeys() || human!=PlayerHuman())return;
    __try {
        if(!Cfg().enabled || !Readable(human,kHumanVehicleCtrl+8) || !IsPlayer(human) || human[kDead]) {
            ClearChoiceContext();return;
        }
        const auto ctrl=At<const void*>(human,kHumanVehicleCtrl);
        const auto v=At<unsigned char*>(human,kHumanVehicleCtrl-8);
        if(!Readable(ctrl,12) || At<int>(ctrl,8)<=0 || !Readable(v,kSeatCount+8) || At<const void*>(v,kSelfCtrl)!=ctrl || v[kDead]) {
            ClearChoiceContext();return;
        }
        if(BodyOf(v)==PluginBody::none)PayloadFrame(v);
        else PumpAircraftPayloadUi(v);
    } __except(EXCEPTION_EXECUTE_HANDLER) { ClearChoiceContext(); }
}

unsigned char* PayloadPicked(const void* vehicle) noexcept {
    const Pick* const p=FindPick(vehicle);
    return p && p->weapon && stepfresh::Fresh(p->seen,kPickFreshSteps) ? p->weapon : nullptr;
}
unsigned char* PayloadOwnSecondaryPicked(const void* vehicle) noexcept {
    const Pick* const p=FindPick(vehicle);
    return p && p->secondary && stepfresh::Fresh(p->seen,kPickFreshSteps) ? p->secondary : nullptr;
}

unsigned char* PayloadSightPicked(const void* vehicle,unsigned index) noexcept {
    unsigned char* weapon=nullptr;
    return PayloadSightWeapons(vehicle,index,&weapon,1)>0 ? weapon : nullptr;
}

namespace {
// PayloadSightWeapons (`both` false) and PayloadTriggerWeapons (`both` true: the primary's group, then the secondary's).
int SeatFireWeapons(const void* vehicle,unsigned index,bool both,unsigned char** out,int capacity) noexcept {
    if(!out || capacity<=0)return 0;
    __try {
        auto* v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!v || !Readable(v,kSeatCount+8) || v[kDead] || index>=SeatCount(v))return 0;
        const auto seat=SeatAt(v,index);
        if(SeatRider(seat)!=Rider::player || At<const void*>(seat,kSeatRider)!=PlayerHuman())return 0;
        PayloadReadout r{};unsigned char* ws[kMostPayload]{};
        r.count=ReadSeat(v,index,ClassOf(v),ws,r);
        const bool current=sightPick.vehicle.Is(v) && sightPick.human.Is(PlayerHuman()) && sightPick.seat==index;
        const Pick* pick=nullptr;
        // Selection ownership lasts until identity/seat/weapon changes, not until a HUD timer expires.
        // Every returned weapon still comes from the live ReadSeat set below. Fire redirects retain
        // their separate kPickFreshSteps guard in PullHook; a slow/pause frame never grants a stale shot.
        if(current)for(const auto& p:picks)if(!p.npc && !p.remote && p.ref.Is(v) && p.seat==index){pick=&p;break;}
        const PayloadFire want=current ? sightPick.control : PayloadFire::primary;
        const auto usable=[&](int i) -> bool {return !Spent(ws[i]);}; // reloading guns retain their sight; permanently spent ones do not
        const auto redirected=[&](unsigned char* w) -> unsigned char* {
            if(pick && Cfg().enabled && (Cfg().stockStores || pick->nativeControl))for(int k=0;k<pick->redirects;++k)if(pick->from[k]==w) {
                for(int j=0;j<r.count;++j)if(ws[j]==pick->to[k] && usable(j))return ws[j];
                return static_cast<unsigned char*>(nullptr);
            }
            return Spent(w) ? nullptr : w;
        };
        PayloadFire group=want==PayloadFire::store ? PayloadFire::secondary : want;
        if(want==PayloadFire::store && pick && pick->weapon && Cfg().enabled && (Cfg().stockStores || pick->nativeControl))
            for(int i=0;i<r.count;++i)if(ws[i]==pick->weapon && usable(i)) {
                // A stock choice represents its whole native trigger group (e.g. both 603 guns).
                group=r.entry[i].fire;
                if(group==PayloadFire::store) {
                    // Stores ride the native secondary if present, otherwise the primary (Switch).
                    // Enumerating that group also requires a live source holder before returning a store.
                    group=PayloadFire::primary;
                    for(int j=0;j<r.count;++j)if(SwitchSecondary(ClassOf(v),ws[j],r.entry[j]))group=PayloadFire::secondary;
                }
                break;
            }
        // The own secondary's group is the one weapon its trigger pulls: the pick (Switch), else the first left.
        const unsigned char* own=pick && pick->secondary ? pick->secondary : nullptr;
        if(!own)for(int i=0;i<r.count && !own;++i)if(IndependentSecondary(ClassOf(v),ws[i]) && usable(i))own=ws[i];
        const auto collect=[&](PayloadFire fire,int count=0) -> int {
            for(int i=0;i<r.count && count<capacity;++i)if(r.entry[i].fire==fire) {
                if(IndependentSecondary(ClassOf(v),ws[i]) && ws[i]!=own)continue;
                // Resolve first: an empty native gun can still pull the selected, loaded store.
                auto* w=redirected(ws[i]);
                if(!w)continue;
                bool duplicate=false;
                for(int j=0;j<count;++j)if(out[j]==w)duplicate=true;
                if(!duplicate)out[count++]=w;
            }
            return count;
        };
        if(both)return collect(PayloadFire::key,collect(PayloadFire::secondary,collect(PayloadFire::primary)));
        if(const int count=collect(group))return count;
        // Missing/expired/spent secondary falls back to a real usable primary, never to an old weapon pointer.
        if(group!=PayloadFire::primary)if(const int count=collect(PayloadFire::primary))return count;
        // Unknown controls have no proven cofire relationship: keep just their existing optic owner.
        for(int i=0;i<r.count;++i)if(r.entry[i].fire==PayloadFire::other && usable(i)){out[0]=ws[i];return 1;}
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}
}  // namespace

int PayloadSightWeapons(const void* vehicle,unsigned index,unsigned char** out,int capacity) noexcept {
    return SeatFireWeapons(vehicle,index,false,out,capacity);
}
int PayloadTriggerWeapons(const void* vehicle,unsigned index,unsigned char** out,int capacity) noexcept {
    return SeatFireWeapons(vehicle,index,true,out,capacity);
}

bool InstallPayload() noexcept {
    __try {
        coaxBeltOk=Matches(kAmmoColorInit,kAmmoColorInitCode,sizeof(kAmmoColorInitCode)) &&
                   Matches(kFireCopy,kFireCopyCode,sizeof(kFireCopyCode));
        Log("HOOK coax belt=%d (a tracer every %d coax rounds)",coaxBeltOk,kCoaxTracerEvery);
        Log("HOOK coax motion=%d/%d (the coax no longer runs the main gun's firing motion)",InstallCoaxMotion(),kMotionClassCount);
        twinOk=Matches(kShotIntervalAt,kShotIntervalCode,sizeof(kShotIntervalCode)) &&
               Matches(kShotCooldownAt,kShotCooldownCode,sizeof(kShotCooldownCode)) &&
               Matches(kCooldownStepAt,kCooldownStepCode,sizeof(kCooldownStepCode)) &&
               Matches(kLatchReadAt,kLatchReadCode,sizeof(kLatchReadCode));
        Log("HOOK twin barrels in turn=%d (the BMPT's 2A42 pair fires left, right, left)",twinOk);
        // Weapon_VehicleShoot as SelfReady / SelfFire read it: its update's base step then lock tick, its fire state's
        // trigger test and fire, the can-fire test and the delay step those mirror.
        selfFireOk=CallsTo(kShootUpdate+0x10,kBaseUpdate) && CallsTo(kShootUpdate+0x1B,kLockTick) &&
                   CallsTo(kShootFireState+0x0D,kTriggerOf) && CallsTo(kShootFireState+0x45,kShootFire) &&
                   Matches(kTriggerOf,kTriggerOfCode,sizeof(kTriggerOfCode)) && Matches(kCanFire,kCanFireCode,sizeof(kCanFireCode)) &&
                   Matches(kDelayStep,kDelayStepCode,sizeof(kDelayStepCode)) &&
                   Matches(kCooldownStepAt,kCooldownStepCode,sizeof(kCooldownStepCode));
        Log("HOOK weapons firing themselves=%d (auto turrets, an NPC crew's coax and own keys: pulled on the frames they fire)",selfFireOk);
        if(!Matches(kPull,kPullCode,sizeof(kPullCode))) {
            Log("HOOK payload=0 (unexpected EDF.dll code at the holder pull: the stock vehicles' stores do not switch)");
            return false;
        }
        unsigned char jump[14]={0xFF,0x25,0,0,0,0};
        const auto to=reinterpret_cast<std::uintptr_t>(&PullHook);
        std::memcpy(jump+6,&to,8);
        pullOk=edf::PatchCode(image+kPull,kPullCode,jump,sizeof(jump));
        Log("HOOK payload=%d (the holder pull lands on the store picked)",pullOk);
        pickNetOk=pullOk && object_net::Install() && object_net::Register(seat_net::kPickMagic,&PickReceived);
        Log("HOOK payload online=%d (a seat's pick to the vehicle's copies, tag 15 'SPCK')",pickNetOk);
        return pullOk;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool NativePayloadControl(const void* vehicle,unsigned index) noexcept {
    __try {
        const auto* v=static_cast<const unsigned char*>(vehicle);
        if(!v || !Readable(v,kSeatCount+8) || v[kDead] || index>=SeatCount(v))return false;
        const auto seat=SeatAt(const_cast<unsigned char*>(v),index);
        const auto holders=At<unsigned char* const*>(seat,kSeatWeapons);
        const auto count=At<std::uint64_t>(seat,kSeatWeaponCount);
        if(count>16 || !Readable(holders,count*8))return false;
        for(std::uint64_t i=0;i<count;++i) {
            if(!Readable(holders[i],kHolderWeapon+8))continue;
            const auto ctrl=At<const unsigned char*>(holders[i],kHolderCtrl);
            if(!Readable(ctrl,12) || At<int>(ctrl,8)<=0)continue;
            const auto weapon=At<const unsigned char*>(holders[i],kHolderWeapon);
            if(!Readable(weapon,kWeaponCharge+4))continue;
            const auto spec=StoreOf(weapon);
            if(spec && (spec->nativeControl || ControlOfSpec(ClassOf(v),spec).key))return true;
        }
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool PayloadAimWeapon(const void* vehicle,unsigned index,const void* source,const unsigned char** out) noexcept {
    if(!out)return false;
    *out=nullptr;
    __try {
        auto* v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!Cfg().enabled || !v || !source || !Readable(v,kSeatCount+8) || v[kDead] || index>=SeatCount(v) || BodyOf(v)!=PluginBody::none)return false;
        const auto identity=ObjRef::Of(v);
        if(!identity.Is(v))return false;
        const auto seat=SeatAt(v,index);
        const bool localSeat=SeatRider(seat)==Rider::player && At<const void*>(seat,kSeatRider)==PlayerHuman();
        const bool npc=!localSeat && AiGunner(v,seat);
        if(!localSeat && !npc)return false;
        PayloadReadout r{};unsigned char* ws[kMostPayload]{};
        r.count=ReadSeat(v,index,ClassOf(v),ws,r,localSeat);
        int from=-1;
        for(int i=0;i<r.count;++i)if(ws[i]==source){from=i;break;}
        if(from<0)return false;
        PayloadFire group=r.entry[from].fire;
        if(group==PayloadFire::store) {
            group=PayloadFire::primary;
            for(int i=0;i<r.count;++i)if(SwitchSecondary(ClassOf(v),ws[i],r.entry[i]))group=PayloadFire::secondary;
        }
        if(group==PayloadFire::other)return false;
        // A weapon on its own key aims as itself: it is no other weapon's redirect and redirects nothing.
        if(r.entry[from].key){*out=Spent(ws[from]) ? nullptr : ws[from];return true;}
        const Pick* picked=nullptr;
        for(const auto& p:picks)if(p.ref.Is(v) && p.seat==index && p.npc==npc && !p.remote){picked=&p;break;}
        const bool fresh=picked && stepfresh::Fresh(picked->seen,kPickFreshSteps) && (Cfg().stockStores || picked->nativeControl);
        bool catalogued=false;
        for(int i=0;i<r.count;++i)catalogued=catalogued || IsStoreWeapon(ws[i]);
        // Only managed payload/native-ammunition controllers opt an unmarked source into the peer's aiming path.
        // Before the first plan, beyond the firing redirect bound, or with this feature disabled the old peer stays native.
        if(!fresh || !(picked->nativeControl || (Cfg().stockStores && catalogued)))return false;
        // A fresh NPC target-loss/no-usable-weapon decision must not resurrect its native guns in the aimer.
        if(npc && fresh && !picked->weapon)return true;
        for(int i=0;i<r.count;++i)if(r.entry[i].fire==group) {
            const unsigned char* target=ws[i];
            if(fresh)for(int k=0;k<picked->redirects;++k)if(picked->from[k]==ws[i]) {target=picked->to[k];break;}
            if(!target)continue;
            // Identity comes from the currently installed, live holder set; stale target pointers are never returned.
            for(int j=0;j<r.count;++j)if(ws[j]==target && !Spent(ws[j])) {*out=ws[j];return true;}
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){*out=nullptr;return false;}
}

void ResetPayload() noexcept {
    ClearChoiceContext();
    ClearRedirect(nullptr);
    for(auto& p:picks)p=Pick{};
    for(auto& r:remotes)r=RemotePick{};
    pickGates.Reset();
    for(auto& x:sentPicks)x=SentPick{};
    latest=PayloadReadout{};latestStep=0;
    sightPick=SightPick{};
    autoTurretsSet=-1;autoTurretHeld=false;
}
}  // namespace crew
