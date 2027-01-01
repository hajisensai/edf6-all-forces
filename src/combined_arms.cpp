// Combined Arms Plain Assault mission runtime (combined_arms.h, combined_arms_logic.h):
//  - Pre-deployment tactical minimap (solo & multiplayer via plugin_net channel 'AFCA'),
//  - Move-area expansion on IG_HEIGEN601 so the rear airfield (z = -1340) is walkable without BigWorld,
//  - Rear Airfield & Forward FARP landing rearm / repair (HP + all weapon holders),
//  - Rear Airfield CSAR rescue helicopter (HeliFerry out & back) + Forward FARP shuttle transfer.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "combined_arms.h"
#include "mech_worm.h"
#include "steel_tide_support.h"
#include "../native/landship_layout.h"
#include "strikes.h"
#include "fleet_escort.h"
#include "config.h"
#include "edf_layout.h"
#include "edf/input_source.h"
#include "layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include "campaign.h"
#include "worldmap.h"
#include "map.h"
#include "range_place.h"
#include "mapbounds.h"
#include "sidecar.h"
#include "seats.h"
#include "mission_packs.h"
#include "heli.h"
#include "body506.h"
#include "plugin_body.h"
#include "playerjet.h"
#include "vhud.h"
#include "online_authority.h"
#include "support_net.h"
#include "plugin_net.h"
#include "netprobe.h"
#include "vecmath.h"
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include "i18n.h"
#include "origin_shift.h"

namespace crew {

namespace {
using namespace combined_arms;

// Verified EDF.dll RVAs (same as aura.cpp & bigworld.cpp).
constexpr unsigned kTeamWalk = 0x5E11D0;
constexpr std::size_t kTeamManager = 0x20B2978;
const unsigned char kTeamWalkSig[] = {0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18, 0x57};

// Weapon holder & magazine offsets (verified in aura.cpp / stores.cpp).
constexpr std::size_t kHolders = 0x640, kHolderCount = 0x648, kHolderStride = 0x40;
constexpr std::size_t kHolderWeapon = 0x10, kHolderCtrl = 0x18;
constexpr std::size_t kWeaponAmmo = 0xBE8, kCapacity = 0x248;
constexpr std::size_t kReloadTime = 0x20C, kReloadLeft = 0xE68, kReloading = 0xE6C;
constexpr std::size_t kHpDiff = 0x5B4;
constexpr std::size_t kHumanVehicle = kHumanVehicleCtrl - sizeof(void*);

constexpr int kKeyCsar = VK_F7;
constexpr int kKeyFarpTransfer = VK_F8;
constexpr float kPlainMoveHalf = 2100.0f;

using WalkFn = void(__fastcall*)(void*, std::int32_t, void*);

bool teamWalkOk = false;

// Shared state between game thread and draw thread.
SRWLOCK hudLock = SRWLOCK_INIT;
CombinedArmsHudSnapshot publishedHud{};
std::atomic<bool> holdsKeys{false};
std::atomic<float> hudScreenW{0.f}, hudScreenH{0.f}, hudScreenScale{1.f};
DeployPointer pointer{};
bool drainClick=false;
// The pad on the pre-deployment panel (XInput bits): its focus, shown while it is the device used last.
constexpr unsigned kPadUp=0x0001,kPadDown=0x0002,kPadA=0x1000;
std::uint16_t prevPad=0;
bool usingPad=false;
int padFocus=0;
rangeplace::Repeat padUp{},padDown{};

// Game-thread mission state.
bool active = false;
bool moveBoxWidened = false;
bool forwardField = false;
bool wideField = false;
SteelSupport steelSupport;
bool deployOpen = false;
bool deployed = false;
bool localReady = false;
bool forceDeploy = false;   // the host's order to go without the rest
bool loneHost = false;      // hosting a room with nobody else in it (NetUpdate)
bool fieldBound = false;    // the pack's rescue pad found: the field's geometry is known, the script can be started
bool deployFailed = false;  // the last placement failed (said once)
Role localRole = Role::ground;
char localPuid[65]{"LOCAL"};
Roster roster{};
RearmState rearm{};
CsarState csar{};
FarpTransfer farpTransfer{};
WeakRef csarHeliRef{};

// Speed measurement for the player's current vehicle.
ObjRef trackedVehRef{};
float trackedVehPos[3]{};
ULONGLONG trackedVehMs = 0;
// The room's origin moved: the positions kept here over a frame move with it.
OriginShiftHook originShift([](const float* off) noexcept {
    if (trackedVehMs) AddOffset(trackedVehPos, off);
    if (csar.phase != CsarPhase::idle) {
        csar.targetX += off[0]; csar.targetY += off[1]; csar.targetZ += off[2];
    }
    if (roster.csarPhase != CsarPhase::idle) AddOffset(roster.csarTarget, off);
});

// Edge-detection for keyboard while overlay or mission is active.
bool prevKeys[10]{};
ULONGLONG lastTickMs = 0;
ULONGLONG lastBroadcastMs = 0;
wchar_t bannerText[128]{};
ULONGLONG bannerUntilMs = 0;

void SetBanner(const wchar_t* text, ULONGLONG durationMs = 4000) noexcept {
    if (!text) return;
    wcsncpy_s(bannerText, text, _TRUNCATE);
    bannerUntilMs = GetTickCount64() + durationMs;
}

void WidenPlainMoveArea() noexcept {
    const float half = wideField ? 10000.0f : forwardField ? 3800.0f : kPlainMoveHalf;
    if (!moveBoxWidened && EnsureMoveArea(half)) {
        moveBoxWidened = true;
        Log("COMBINED_ARMS move_limit at least %.0f m across", 2.0f * half);
    }
}

bool TeleportHumanTo(unsigned char* human, float x, float z) noexcept {
    if (!human || !Readable(human, kPosition + 12)) return false;
    float y = 20.0f;
    if (forwardField && InAirfield(x, z, true, wideField)) {
        y = kFieldHeight;
    } else if (!MapGroundNear(x, z, 200.0f, &y, true)) {
        const float a[3]{x, 300.0f, z}, b[3]{x, -100.0f, z};
        float hit[3]{};
        if (MapRay(a, b, hit) < 0.0f) return false;
        y = hit[1];
    }
    // A visual transform write is discarded by the next controller update.
    const float pos[3]{x, y + 0.6f, z};
    return WarpHuman(human, pos);
}

bool HolderAlive(const unsigned char* holder) noexcept {
    const auto ctrl = At<const unsigned char*>(holder, kHolderCtrl);
    return ctrl && Readable(ctrl, 0x10) && At<std::int32_t>(ctrl, 8) > 0;
}

bool OwnedHere(const unsigned char* o) noexcept {
    if (!InSession()) return true;
    const auto flags = At<std::uint16_t>(o, 0x128);
    return online::LocalCopy(flags) ? IsOnlineAuthority(o) : (flags & 1) == 0;
}

bool VehicleNeedsSupply(unsigned char* v) noexcept {
    if (!v || !Readable(v, kHolders + 16)) return false;
    const float hp = At<float>(v, kHp);
    const float hpMax = At<float>(v, kHpMax);
    if (hpMax > 1.0f && hp < hpMax * 0.995f) return true;
    const auto n = At<std::uint64_t>(v, kHolderCount);
    const auto base = At<unsigned char*>(v, kHolders);
    if (n && n <= 16 && Readable(base, n * kHolderStride)) {
        for (std::uint64_t i = 0; i < n; ++i) {
            const auto h = base + i * kHolderStride;
            if (!HolderAlive(h)) continue;
            const auto w = At<unsigned char*>(h, kHolderWeapon);
            if (!w || !Readable(w, kReloading + 4)) continue;
            const std::int32_t cap = At<std::int32_t>(w, kCapacity);
            const std::int32_t ammo = At<std::int32_t>(w, kWeaponAmmo);
            const std::int32_t rleft = At<std::int32_t>(w, kReloadLeft);
            if ((cap > 0 && ammo < cap) || rleft > 0) return true;
        }
    }
    return false;
}

void ApplyRearmAndRepair(unsigned char* v) noexcept {
    if (!v || !Readable(v, kHolders + 16)) return;
    // Repair HP on owning authority (matching aura.cpp +0x5B4 online diff sync).
    const float hp = At<float>(v, kHp);
    const float hpMax = At<float>(v, kHpMax);
    if (OwnedHere(v) && hpMax > 1.0f && hp < hpMax) {
        const float delta = hpMax - hp;
        Put<float>(v, kHp, hpMax);
        if (InSession() && Readable(v, kHpDiff + 4)) {
            Put<float>(v, kHpDiff, At<float>(v, kHpDiff) + delta);
        }
    }
    // Refill every weapon holder's magazine and finish any reload.
    const auto n = At<std::uint64_t>(v, kHolderCount);
    const auto base = At<unsigned char*>(v, kHolders);
    if (n && n <= 16 && Readable(base, n * kHolderStride)) {
        for (std::uint64_t i = 0; i < n; ++i) {
            const auto h = base + i * kHolderStride;
            if (!HolderAlive(h)) continue;
            const auto w = At<unsigned char*>(h, kHolderWeapon);
            if (!w || !Readable(w, kReloading + 4)) continue;
            const std::int32_t cap = At<std::int32_t>(w, kCapacity);
            if (cap > 0) Put<std::int32_t>(w, kWeaponAmmo, cap);
            if (At<std::int32_t>(w, kReloadLeft) > 0) Put<std::int32_t>(w, kReloadLeft, 1);
        }
    }
}

bool IsFixedWingOrGunship(const unsigned char* v) noexcept {
    if (!v) return false;
    if (IsPlayerJet(v)) return true;
    const PluginBody b = BodyOf(v);
    return b == PluginBody::jet || b == PluginBody::playerJet;
}

// Team walk visitor to locate the Rear Airfield CSAR rescue helicopter (spawned near kCsarPadX/Z).
struct FindCsarHeli {
    void** vtable;
    bool forward = false;
    bool wide = false;
    unsigned char* best = nullptr;
    unsigned char* stray = nullptr;   // the neutral rescue crew parked where no pad of this build is
    float bestDist = 180.0f;
    static void __fastcall Destroy(void*, unsigned) noexcept {}
    static void __fastcall Visit(void* self, unsigned char* o) noexcept {
        auto* f = static_cast<FindCsarHeli*>(self);
        if (!o || !Readable(o, kTeam + 4) || o[kDead]) return;
        if (!UsesHelicopterPilot(o) || !objref::Exists(ObjRef::Of(o))) return;
        const float* p = reinterpret_cast<const float*>(o + kPosition);
        const float base = Dist2D(p[0], p[2], kCsarPadX, kCsarPadZ);
        const float field = Dist2D(p[0], p[2], kFieldPadX, kFieldPadZ);
        const float rear = Dist2D(p[0], p[2], kFieldPadX, kFieldPadZ + kRearShift);
        const float d = std::fmin(rear, std::fmin(field, base));
        if (d < f->bestDist) {
            f->wide = rear < base && rear < field;
            f->forward = f->wide || field < base;
            f->bestDist = d;
            f->best = o;
        } else if (d >= 180.0f && At<int>(o, kTeam) == kTeamNeutral) f->stray = o;
    }
};

void* kFindCsarVtable[] = {reinterpret_cast<void*>(&FindCsarHeli::Destroy),
                           reinterpret_cast<void*>(&FindCsarHeli::Visit)};

// The mission script waits for the neutral rescue crew to change sides before its first wave. A pack of another build
// parks it elsewhere: deploying anyway left the player on an empty battlefield for good (2026-12-21 log). Refused here.
void RefusePack(const unsigned char* heli) noexcept {
    const float* p = reinterpret_cast<const float*>(heli + kPosition);
    Log("COMBINED_ARMS REFUSED: the mission pack is another build's (rescue pad at %.0f, %.0f, land battleship revision %d needed). " LANDSHIP_REBUILD, p[0], p[2], landship::layout::revision);
    deployOpen = false;
    holdsKeys.store(false, std::memory_order_relaxed);
    SetBanner(EDF_TR(L"陆地战舰资源包与插件版本不一致，任务无法开始：请按 EDF6VehicleCrew.log 里的命令重新生成并安装"), 24ull * 3600 * 1000);
}

// The battle's ships are moved by a plugin that comes with their pack, not with this one's installer. It and this
// plugin must be of the same revision. Packs before 1222 have no such export.
bool FleetCurrent() noexcept {
    const HMODULE fleet = GetModuleHandleW(L"EDF6LandBattleship.dll");
    if (!fleet) return false;
    const auto revision = reinterpret_cast<const char*(__cdecl*)()>(
        reinterpret_cast<void*>(GetProcAddress(fleet, "EDF6LandBattleship_RevisionV1")));
    char wanted[40];
    std::snprintf(wanted, sizeof(wanted), "LANDSHIP_REVISION=%d", landship::layout::revision);
    return revision && std::strcmp(revision(), wanted) == 0;
}

unsigned char* ResolveCsarHeli() noexcept {
    if (csarHeliRef) {
        if (LivePilotHelicopter(csarHeliRef)) return csarHeliRef.Obj();
        csarHeliRef.Reset();
        // Let StepCsar cancel this pilot's old trip before a replacement
        // can be selected, even if it is already standing on the same pad.
        if (csar.phase != CsarPhase::idle) return nullptr;
    }
    if (!teamWalkOk) return nullptr;
    __try {
        void* const mgr = *reinterpret_cast<void**>(image + kTeamManager);
        if (!mgr) return nullptr;
        FindCsarHeli finder{kFindCsarVtable};
        // The rescue crew is neutral on the apron until the deployment order.
        const std::int32_t teams[]{kTeamNeutral, 2};
        for (std::int32_t team : teams) {
            reinterpret_cast<WalkFn>(image + kTeamWalk)(mgr, team, &finder);
        }
        if (finder.best && (finder.forward || finder.wide) && deployOpen && !fieldBound && !FleetCurrent()) {
            RefusePack(finder.best);
            return nullptr;
        }
        if (finder.best) {
            csarHeliRef = ObjRef::Of(finder.best);
            if (!LivePilotHelicopter(csarHeliRef)) { csarHeliRef.Reset(); return nullptr; }
            // Both packs use row 8. Bind the geometry of the actual pad
            // before the pilot leaves, and keep it after the helicopter dies.
            if (deployOpen && (finder.forward != forwardField || finder.wide != wideField)) {
                forwardField = finder.forward;
                wideField = finder.wide;
                moveBoxWidened = false;
                WidenPlainMoveArea();
            }
            fieldBound = true;
            HeliKeep(finder.best);
            Log("COMBINED_ARMS bound CSAR %p forwardField=%d", finder.best, forwardField);
        } else if (deployOpen && !fieldBound && finder.stray) RefusePack(finder.stray);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return csarHeliRef.Obj();
}

bool HasPlayerPassenger(unsigned char* heli) noexcept {
    if (!heli || !Readable(heli, kDead + 1) || heli[kDead]) return false;
    const unsigned seats = SeatCount(heli);
    for (unsigned i = 0; i < seats; ++i) {
        if (SeatRider(SeatAt(heli, i)) == Rider::player) return true;
    }
    return false;
}

void BroadcastRoster() noexcept {
    if (!plugin_net::Ready() || !plugin_net::Host()) return;
    unsigned char buf[1024]{};
    const std::size_t n = EncodeState(roster, buf, sizeof(buf));
    if (n > 0) plugin_net::Broadcast(buf, n);
}

void SendLocalPick() noexcept {
    if (!plugin_net::Ready()) return;
    if (plugin_net::Host()) {
        UpsertMember(roster, localPuid, localRole, localReady);
        BroadcastRoster();
    } else {
        unsigned char buf[32]{};
        const std::size_t n = EncodePick(localRole, localReady, buf, sizeof(buf));
        if (n > 0) plugin_net::SendHost(buf, n);
    }
}

void CommitDeploy(unsigned char* human) noexcept {
    if (deployed || !fieldBound) return;   // the choice stands: asked again every frame until the field is there
    const int slot = RoleSlotIndex(roster, localPuid, localRole);
    const SpawnPoint sp = DeployPoint(localRole, slot, forwardField, wideField);
    if (!TeleportHumanTo(human, sp.x, sp.z)) {
        if (!deployFailed) Log("COMBINED_ARMS could not place player at (%.0f, %.0f) yet", sp.x, sp.z);
        deployFailed = true;
        return;
    }
    if (auto* rescue = ResolveCsarHeli(); rescue && At<int>(rescue, kTeam) == kTeamNeutral) {
        SetObjectTeam(rescue, 2);
        Log("COMBINED_ARMS rescue crew dispatched, team=%d", At<int>(rescue, kTeam));
    }
    deployed = true;
    deployOpen = false;
    drainClick=true;
    holdsKeys.store(drainClick, std::memory_order_relaxed);
    roster.deployed = true;
    if (IsAirRole(localRole)) {
        SetBanner(EDF_TR(L"已部署至前线机场停机坪：登机后沿跑道滑跑起飞"), 5000);
    } else if (localRole == Role::heli) {
        SetBanner(EDF_TR(L"已部署至前线 FARP 直升机坪"), 4000);
    } else {
        SetBanner(EDF_TR(L"已部署至前线集结地：向中央平原推进！"), 4000);
    }
    Log("COMBINED_ARMS deployed local player role=%d slot=%d at (%.0f, %.0f)",
        static_cast<int>(localRole), slot, sp.x, sp.z);
    if (plugin_net::Ready() && plugin_net::Host()) BroadcastRoster();
}

bool KeyPressedEdge(int idx, int vk) noexcept {
    const bool down = (edf::AsyncKey(vk) & 0x8000) != 0;
    const bool edge = down && !prevKeys[idx];
    prevKeys[idx] = down;
    return edge;
}

DeployLink Link() noexcept { return LinkOf(InSession(), plugin_net::Ready(), loneHost, SupportNetShut()); }

void StepPreDeployInput(unsigned char* human) noexcept {
    // MapHoldsKeys includes this very overlay. Its owner must still read input.
    const DeployLink link = Link();
    const bool online = link == DeployLink::online;
    const bool host = online && plugin_net::Host();
    const float width=hudScreenW.load(std::memory_order_relaxed);
    const float height=hudScreenH.load(std::memory_order_relaxed);
    const float scale=hudScreenScale.load(std::memory_order_relaxed);
    const auto layout=ComputeLayout(width,height,scale,forwardField,wideField);
    float dx=0.f,dy=0.f;
    const bool front=MapPointerInput(human,&dx,&dy);
    const bool left=front && (edf::AsyncKey(VK_LBUTTON)&0x8000)!=0;
    int target=pointer.Move(layout,host,width,height,front,dx,dy,left);
    // Keyboard shortcuts 1..6 pick roles; Space/Enter toggles ready / deploys.
    const auto down=[](int vk){return (edf::AsyncKey(vk)&0x8000)!=0;};
    const bool keys=ShortcutKeys(front,down(VK_CONTROL),down(VK_MENU));
    bool keyed=false;
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        if (KeyPressedEdge(i, '1' + i) && keys) { target = i; keyed = true; }
    }
    const bool enter = KeyPressedEdge(6, VK_RETURN) && keys;
    const bool space = KeyPressedEdge(7, VK_SPACE) && keys;
    if (enter || space) {
        target = host && enter && down(VK_SHIFT) ? kTargetForce : kTargetReady;
        keyed = true;
    }
    // The pad (the D-pad or the left stick moves the focus, A takes it); the device used last is the one shown.
    std::uint16_t pad=0;
    if(!front)prevPad=0xFFFF;   // held while the window is away: no press when it is back
    if(!front || !MapPadMenuButtons(&pad))pad=0;
    const unsigned fresh=pad & ~static_cast<unsigned>(prevPad);
    const std::uint64_t now=GetTickCount64();
    const bool up=rangeplace::Repeats(padUp,(pad&kPadUp)!=0,(prevPad&kPadUp)!=0,now);
    const bool below=rangeplace::Repeats(padDown,(pad&kPadDown)!=0,(prevPad&kPadDown)!=0,now);
    if(front)prevPad=pad;
    if(keyed || (front && (dx!=0.f || dy!=0.f || left)))usingPad=false;
    else if(fresh&(kPadUp|kPadDown|kPadA)) {
        if(!usingPad)padFocus=static_cast<int>(localRole);
        usingPad=true;
    }
    if(usingPad) {
        padFocus=StepFocus(padFocus,below && !up ? 1 : up && !below ? -1 : 0,host);
        if(fresh&kPadA)target=padFocus;
    }
    const bool wantForce=target==kTargetForce && host;
    if(target>=0 && Cfg().debug)Log("COMBINED_ARMS pointer %.1f %.1f pad=%d target=%d",pointer.x,pointer.y,usingPad,target);
    bool changed = false;
    if (target >= 0 && target < static_cast<int>(Role::count) && static_cast<Role>(target) != localRole) {
        localRole = static_cast<Role>(target);
        localReady = false;
        changed = true;
    }
    if (target == kTargetReady) {
        localReady = link == DeployLink::solo || !localReady;
        changed = true;
    }

    if (changed) {
        UpsertMember(roster, localPuid, localRole, localReady);
        SendLocalPick();
    }

    if (wantForce) forceDeploy = true;
    const bool everyone = online && static_cast<unsigned>(roster.count) == plugin_net::PeerCount()+1u && AllReady(roster);
    if (DeployNow(link, host, localReady, forceDeploy, everyone, roster.deployed)) CommitDeploy(human);
}

void PublishCsarChange(CsarPhase before) noexcept {
    if (before != csar.phase) {
        roster.csarPhase = csar.phase;
        roster.csarTarget[0] = csar.targetX;
        roster.csarTarget[1] = csar.targetY;
        roster.csarTarget[2] = csar.targetZ;
        if (csar.phase == CsarPhase::waiting) SetBanner(EDF_TR(L"搜救直升机已降落，请登机返回前线机场！"), 5000);
        else if (csar.phase == CsarPhase::returning) SetBanner(EDF_TR(L"搜救直升机起飞返航：正在运回前线机场"), 4500);
        else if (csar.phase == CsarPhase::arrived) SetBanner(EDF_TR(L"已抵达前线机场停机坪，可下机换乘战机"), 4500);
        BroadcastRoster();
    }
}

void StepCsarHost(float dt) noexcept {
    const CsarPhase before = csar.phase;
    unsigned char* const heli = ResolveCsarHeli();
    if (!heli) {
        StepCsar(csar, false, 0.0f, 0.0f, false, false, dt);
        PublishCsarChange(before);
        return;
    }
    HeliKeep(heli);
    const float* hp = reinterpret_cast<const float*>(heli + kPosition);
    const bool grounded = HeliGrounded(heli) || GroundClearance(hp) < 4.0f;
    const bool pilotAboard = HasPlayerPassenger(heli);
    StepCsar(csar, true, hp[0], hp[2], grounded, pilotAboard, dt, forwardField, wideField);

    if (csar.phase == CsarPhase::inbound) {
        const float target[3]{csar.targetX, csar.targetY, csar.targetZ};
        HeliFerry(heli, target, true);
    } else if (csar.phase == CsarPhase::waiting) {
        const float target[3]{csar.targetX, csar.targetY, csar.targetZ};
        HeliFerry(heli, target, true);
    } else if (csar.phase == CsarPhase::returning || csar.phase == CsarPhase::arrived ||
               (forwardField && csar.phase == CsarPhase::idle)) {
        const float pad[3]{forwardField ? kFieldPadX : kCsarPadX,
                           forwardField ? kFieldHeight : 12.0f, forwardField ? kFieldPadZ + Shift(wideField) : kCsarPadZ};
        HeliFerry(heli, pad, true);
    } else if (before != CsarPhase::idle) {
        HeliFerry(heli, nullptr, false);
    }

    PublishCsarChange(before);
}

// --- plugin_net channel callbacks ('AFCA') ---
void NetUpdate(const CommandNetworkContext& c, std::uint64_t) noexcept {
    loneHost = c.ready && c.host && !c.peerCount;
    if (c.ready && c.localPuid && c.localPuid[0]) {
        const bool changed = std::strcmp(localPuid, c.localPuid) != 0;
        const int index = FindMember(roster, localPuid);
        std::memset(localPuid, 0, sizeof(localPuid));
        const std::size_t n = std::strlen(c.localPuid);
        std::memcpy(localPuid, c.localPuid, n < 64 ? n : 64);
        if (changed && deployOpen && index >= 0)
            std::memcpy(roster.members[index].puid, localPuid, sizeof(localPuid));
    }
}

bool NetReceive(std::uint32_t peer, const char* puid, const void* bytes, std::size_t size, std::uint64_t) noexcept {
    if (!OwnedPacket(bytes, size)) return false;
    if (!active) return true;
    if (worm::IsPose(bytes,size)) {
        if (deployed && !plugin_net::Host() && plugin_net::Ready() && peer==plugin_net::HostPeer())
            worm::Receive(bytes,size);
        return true;
    }
    if (plugin_net::Host()) {
        Role r = Role::ground;
        bool rd = false;
        if (DecodePick(bytes, size, &r, &rd)) {
            if (puid && puid[0] && UpsertMember(roster, puid, r, rd)) {
                BroadcastRoster();
            }
            return true;
        }
        float cx = 0.0f, cy = 0.0f, cz = 0.0f;
        if (DecodeCsarRequest(bytes, size, &cx, &cy, &cz)) {
            if (RequestCsar(csar, cx, cy, cz, puid, forwardField, wideField)) {
                roster.csarPhase = csar.phase;
                roster.csarTarget[0] = cx; roster.csarTarget[1] = cy; roster.csarTarget[2] = cz;
                SetBanner(EDF_TR(L"收到飞行员求救：搜救直升机已起飞！"), 4500);
                BroadcastRoster();
            }
            return true;
        }
        return false;
    }
    if (peer != plugin_net::HostPeer()) return true;
    Roster next{};
    if (DecodeState(bytes, size, &next)) {
        roster = next;
        csar.phase = next.csarPhase;
        csar.targetX = next.csarTarget[0];
        csar.targetY = next.csarTarget[1];
        csar.targetZ = next.csarTarget[2];
        return true;
    }
    return false;
}

void NetJoined(std::uint32_t peer) noexcept {
    if (!active || !plugin_net::Host()) return;
    unsigned char buf[1024]{};
    const std::size_t n = EncodeState(roster, buf, sizeof(buf));
    if (n > 0) plugin_net::Send(peer, buf, n);
}

void NetReset() noexcept {
    worm::OnlineReset();
    // Keep local solo state untouched; online roster refreshes on next mission tick.
    loneHost = false;
}

}  // namespace

namespace combined_arms {
void PublishHudGeometry(float width, float height, float scale) noexcept {
    if (width > 100.0f && height > 100.0f) {
        hudScreenW.store(width, std::memory_order_relaxed);
        hudScreenH.store(height, std::memory_order_relaxed);
        hudScreenScale.store(scale > 0.1f ? scale : 1.0f, std::memory_order_relaxed);
    }
}
}  // namespace combined_arms

unsigned CombinedArmsTransitSeconds() noexcept { return active && wideField ? 120u : 0u; }

bool InstallCombinedArms() noexcept {
    teamWalkOk = Matches(kTeamWalk, kTeamWalkSig, sizeof(kTeamWalkSig));
    Log("HOOK combined_arms teamWalk=%d", teamWalkOk);
    return true;
}

void ResetCombinedArms() noexcept {
    worm::Reset();
    fleetescort::enabled=false;
    for(auto& h:fleetescort::hulls)h={};
    active = false;
    forwardField = false;
    wideField = false;
    steelSupport = {};
    moveBoxWidened = false;
    deployOpen = false;
    deployed = false;
    localReady = false;
    forceDeploy = fieldBound = deployFailed = false;
    localRole = Role::ground;
    roster = Roster{};
    rearm = RearmState{};
    csar = CsarState{};
    farpTransfer = FarpTransfer{};
    csarHeliRef.Reset();
    trackedVehRef = ObjRef{};
    trackedVehMs = 0;
    pointer={};drainClick=false;
    prevPad=0;usingPad=false;padFocus=0;padUp=padDown={};
    std::memset(prevKeys, 0, sizeof(prevKeys));
    lastTickMs = 0;
    lastBroadcastMs = 0;
    bannerText[0] = 0;
    bannerUntilMs = 0;
    holdsKeys.store(false, std::memory_order_relaxed);
    AcquireSRWLockExclusive(&hudLock);
    publishedHud = CombinedArmsHudSnapshot{};
    ReleaseSRWLockExclusive(&hudLock);
}

bool IsCombinedArmsMission() noexcept {
    return GameContentId() == packs::kRange && worldmapui::CurrentMission() == kMissionRow;
}

bool SteelTideActive() noexcept { return active && forwardField && deployed; }

void CombinedArmsTick() noexcept {
    const bool inMission = IsCombinedArmsMission();
    if (!inMission) {
        if (active) ResetCombinedArms();
        return;
    }
    const ULONGLONG now = GetTickCount64();
    const float dt = lastTickMs ? static_cast<float>(now - lastTickMs) * 0.001f : (1.0f / 60.0f);
    lastTickMs = now;

    unsigned char* const human = PlayerHuman();
    if (!active) {
        active = true;
        deployOpen = true;
        deployed = false;
        localReady = false;
        UpsertMember(roster, localPuid, localRole, false);
        // A key still down from the briefing is no choice here.
        for (int i = 0; i < 10; ++i) prevKeys[i] = true;
        prevPad = 0xFFFF;
        holdsKeys.store(true, std::memory_order_relaxed);
        Log("COMBINED_ARMS mission started: opening pre-deployment tactical minimap");
    }

    WidenPlainMoveArea();

    if(SteelTideActive()) {
        using ReadFleet=void(*)(float*);
        static const auto read=[] {
            const auto module=GetModuleHandleW(L"EDF6LandBattleship.dll");
            const auto proc=module ? GetProcAddress(module,"EDF6LandedFleetV1") : nullptr;
            ReadFleet fn{};
            std::memcpy(&fn,&proc,sizeof(fn));
            return fn;
        }();
        fleetescort::enabled=read!=nullptr;
        float poses[12]{};
        if(read)read(poses);
        for(int lane=0;lane<3;++lane) {
            auto& h=fleetescort::hulls[lane];
            const float* p=poses+4*lane;
            if(Cfg().debug && !h.fx && !h.fz && (p[2] || p[3]))
                Log("STEEL escort lane %d landed (%.0f,%.0f)",lane,p[0],p[1]);
            h={p[0],p[1],p[2],p[3]};
        }
    }
    if(deployed && forwardField && Cfg().debug) {
        using Counts=void(*)(unsigned*,unsigned*,unsigned*);
        static const auto counts=[] {
            const auto module=GetModuleHandleW(L"EDF6LandBattleship.dll");
            const auto proc=module ? GetProcAddress(module,"EDF6DeckCounts") : nullptr;
            Counts fn{};
            std::memcpy(&fn,&proc,sizeof(fn));
            return fn;
        }();
        static unsigned last=0;
        unsigned registered=0,fired=0,denied=0;
        if(counts)counts(&registered,&fired,&denied);
        if(last!=registered+fired+denied) {
            last=registered+fired+denied;
            if(last<40 || last%20==0)Log("STEEL deck controllers=%u launches=%u blocked=%u",registered,fired,denied);
        }
    }
    if (deployOpen && human) {
        holdsKeys.store(true, std::memory_order_relaxed);
        // Bind the parked crew before it can drift out of the apron search.
        if (auto* parked = ResolveCsarHeli()) HeliKeep(parked);
        if (deployOpen) StepPreDeployInput(human);
        if (plugin_net::Ready() && plugin_net::Host() && now - lastBroadcastMs >= 500) {
            lastBroadcastMs = now;
            BroadcastRoster();
        } else if (plugin_net::Ready() && !plugin_net::Host() && now - lastBroadcastMs >= 500) {
            const int i = FindMember(roster, localPuid);
            if (i < 0 || roster.members[i].role != localRole || roster.members[i].ready != localReady)
                SendLocalPick();
            lastBroadcastMs = now;
        }
    } else {
        std::uint16_t pad=0;
        drainClick=drainClick && (((edf::AsyncKey(VK_LBUTTON)|edf::AsyncKey(VK_RETURN)|edf::AsyncKey(VK_SPACE))&0x8000)!=0 ||
                                  (MapPadButtons(&pad) && (pad&kPadA)!=0));
        holdsKeys.store(drainClick, std::memory_order_relaxed);
    }

    // Host (or solo) manages the Rear Airfield CSAR rescue helicopter.
    const bool isAuthority = !plugin_net::Ready() || plugin_net::Host();
    if (deployed && forwardField) {
        steelSupport.Step(GameMs(), isAuthority, [](barrage::Kind kind, float x, float z) {
            const float target[] = {x, 0, z}, heading[] = {0, 0, 1};
            return BarrageStart(static_cast<int>(kind), PlayerHuman(), target, heading,
                                SteelSupport::Damage(kind), true) == BarrageResult::started;
        });
    }
    if (deployed && isAuthority) {
        StepCsarHost(dt);
    }

    CombinedArmsHudSnapshot snap{};
    snap.active = true;
    snap.forwardField = forwardField;
    snap.wide = wideField;
    snap.pad = usingPad;
    snap.cursorX = usingPad ? -1.0f : pointer.x;
    snap.cursorY = usingPad ? -1.0f : pointer.y;
    snap.hot = usingPad ? padFocus : pointer.pressed >= 0 ? (pointer.hot == pointer.pressed ? pointer.hot : -1) : pointer.hot;
    snap.pressed = usingPad ? ((prevPad & kPadA) != 0 ? padFocus : -1) : pointer.hot == pointer.pressed ? pointer.pressed : -1;
    snap.deployOpen = deployOpen;
    snap.linked = plugin_net::Ready();
    snap.online = Link() != DeployLink::solo;
    snap.host = !snap.online || plugin_net::Host();
    snap.localRole = localRole;
    snap.localReady = localReady;
    snap.roster = roster;
    snap.csarPhase = csar.phase;
    if (LivePilotHelicopter(csarHeliRef)) {
        snap.csarHeliAlive = true;
        std::memcpy(snap.csarHeliPos, csarHeliRef.Obj() + kPosition, 12);
    }

    if (deployed && human && Readable(human, kPosition + 12)) {
        const bool alive = human[kDead] == 0 && At<float>(human, kHp) > 0.0f;
        const bool onFoot = HumanOnFoot(human);
        unsigned char* const veh = onFoot ? nullptr : At<unsigned char*>(human, kHumanVehicle);
        const float* pos = (veh && Readable(veh, kPosition + 12))
                               ? reinterpret_cast<const float*>(veh + kPosition)
                               : reinterpret_cast<const float*>(human + kPosition);
        snap.alive = alive;
        snap.onFoot = onFoot;
        std::memcpy(snap.playerPos, pos, 12);
        snap.inAirfield = InAirfield(pos[0], pos[2], forwardField, wideField);
        snap.inFarp = InFarp(pos[0], pos[2]);

        // 1. Rear Airfield & Forward FARP landing rearm / repair
        if (alive && veh && Readable(veh, kPosition + 12) && !veh[kDead]) {
            const bool isAir = IsFixedWingOrGunship(veh);
            const bool isHeli = !isAir && IsHelicopter(veh);
            snap.inHeli = isHeli;
            snap.inAirVehicle = isAir;
            if (isHeli || isAir) {
                float speed = 0.0f;
                if (trackedVehRef.Is(veh) && trackedVehMs && now > trackedVehMs) {
                    const float sec = static_cast<float>(now - trackedVehMs) * 0.001f;
                    if (sec > 0.001f && sec < 0.5f) {
                        const float dx = pos[0] - trackedVehPos[0];
                        const float dz = pos[2] - trackedVehPos[2];
                        speed = std::sqrt(dx * dx + dz * dz) / sec;
                    }
                }
                trackedVehRef = ObjRef::Of(veh);
                std::memcpy(trackedVehPos, pos, 12);
                trackedVehMs = now;

                const float clear = GroundClearance(pos);
                const bool grounded = isHeli ? (HeliGrounded(veh) || (clear != kNoGround && clear < 4.5f))
                                             : (clear != kNoGround && clear < 5.5f);
                FuelReading fuel{};
                const bool hasTank = FuelGauge(veh, &fuel);
                snap.fuelOnly = isAir && InRefuelStrip(pos[0], pos[2], wideField);
                snap.guidance = Guide(pos[0], pos[2], speed, hasTank ? fuel.sec : -1.0f, forwardField, wideField && isAir);
                const bool needs = (hasTank && fuel.share < .995f && OwnedHere(veh)) ||
                                   (!snap.fuelOnly && VehicleNeedsSupply(veh));
                const RearmStatus rs = StepRearm(rearm, pos[0], pos[2], isHeli, grounded, speed, needs, dt, forwardField, wideField);
                if (rs == RearmStatus::completed) {
                    const bool filled = hasTank && OwnedHere(veh) && RefillAircraftFuel(veh);
                    if (!snap.fuelOnly) ApplyRearmAndRepair(veh);
                    SetBanner(snap.fuelOnly ? (filled ? L"FUEL 100%" : L"FUEL --") : rearm.atFarp ? EDF_TR(L"前线 FARP 补给与维修完成！") : EDF_TR(L"前线机场装填与维修完成！"), 3500);
                    Log("COMBINED_ARMS rearm & repair completed for %p at %s", veh, snap.fuelOnly ? "Fuel" : rearm.atFarp ? "FARP" : "Airfield");
                }
                snap.rearmStatus = rearm.status;
                snap.rearmProgress = rearm.progress;
                snap.rearmAtFarp = rearm.atFarp;
            }
        } else {
            rearm.progress = 0.0f;
            rearm.status = RearmStatus::idle;
        }

        // 2. CSAR rescue helicopter call (F7 when alive on foot outside Rear Airfield)
        const bool csarPressed = KeyPressedEdge(8, kKeyCsar);
        if (csarPressed && alive && onFoot && !snap.inAirfield) {
            if (isAuthority) {
                if (RequestCsar(csar, pos[0], pos[1], pos[2], localPuid, forwardField, wideField)) {
                    roster.csarPhase = csar.phase;
                    roster.csarTarget[0] = pos[0]; roster.csarTarget[1] = pos[1]; roster.csarTarget[2] = pos[2];
                    SetBanner(EDF_TR(L"已呼叫搜救直升机，请原地等待接应！"), 4500);
                    BroadcastRoster();
                } else {
                    SetBanner(EDF_TR(L"搜救直升机正在执行任务中"), 2500);
                }
            } else {
                unsigned char buf[64]{};
                const std::size_t n = EncodeCsarRequest(pos[0], pos[1], pos[2], buf, sizeof(buf));
                if (n > 0) {
                    plugin_net::SendHost(buf, n);
                    SetBanner(EDF_TR(L"已向房主请求搜救直升机！"), 3500);
                }
            }
        }

        // 3. Forward FARP shuttle transfer to Rear Airfield (F8 when alive on foot inside FARP)
        const bool farpPressed = KeyPressedEdge(9, kKeyFarpTransfer);
        if (farpPressed && alive && onFoot && snap.inFarp && !farpTransfer.active) {
            farpTransfer.active = true;
            farpTransfer.progress = 0.0f;
            SetBanner(EDF_TR(L"正在从前线 FARP 转运回前线机场（保持在坪内 5 秒）..."), 5000);
        }
        if (StepFarpTransfer(farpTransfer, alive, onFoot, pos[0], pos[2], dt) &&
            TeleportHumanTo(human, forwardField ? 300.0f : kAirfieldReturnX, forwardField ? -3432.0f + Shift(wideField) : kAirfieldReturnZ)) {
            SetBanner(EDF_TR(L"已转运回前线机场停机坪"), 4000);
            Log("COMBINED_ARMS player transferred from Forward FARP to Rear Airfield");
        }
        snap.farpTransferActive = farpTransfer.active;
        snap.farpTransferProgress = farpTransfer.progress;
        // Last use of the rider and vehicle this frame: native damage can dismount or kill them.
        {
            const int previous=worm::TransitPulse();
            // A shut support link can relax the deployment panel but must
            // never start an independent copy of the boss in a live room.
            if (snap.online || InSession()) worm::OnlineTick(human,snap.playerPos,onFoot,alive);
            else {worm::OnlineReset();worm::Tick(human,snap.playerPos,onFoot,alive);}
            const int pulse=worm::TransitPulse();
            if (pulse!=previous && pulse) {
                wchar_t msg[96]{};
                swprintf_s(msg,L"机械世吞  ·  %d / 5",pulse);
                SetBanner(msg,1050);
            }
        }
    }

    if (bannerUntilMs > now) {
        wcsncpy_s(snap.banner, bannerText, _TRUNCATE);
        snap.bannerUntilMs = bannerUntilMs;
    }

    AcquireSRWLockExclusive(&hudLock);
    publishedHud = snap;
    ReleaseSRWLockExclusive(&hudLock);
}

bool CombinedArmsHoldsKeys() noexcept {
    return holdsKeys.load(std::memory_order_relaxed);
}

bool CombinedArmsHudState(CombinedArmsHudSnapshot* out) noexcept {
    if (!out) return false;
    AcquireSRWLockShared(&hudLock);
    *out = publishedHud;
    ReleaseSRWLockShared(&hudLock);
    return out->active;
}

plugin_net::Channel CombinedArmsNetChannel() noexcept {
    plugin_net::Channel c{};
    c.name = "combined_arms";
    c.magic = kNetMagic;
    c.version = kNetVersion;
    c.minSize = 11;
    c.maxSize = 1024;
    c.receive = &NetReceive;
    c.local = true;
    c.takesState = &worm::IsPose;
    c.update = &NetUpdate;
    c.joined = &NetJoined;
    c.reset = &NetReset;
    return c;
}

}  // namespace crew
