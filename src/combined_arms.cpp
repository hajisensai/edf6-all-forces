// Combined Arms Plain Assault mission runtime (combined_arms.h, combined_arms_logic.h):
//  - Pre-deployment tactical minimap (solo & multiplayer via plugin_net channel 'AFCA'),
//  - Move-area expansion on IG_HEIGEN601 so the rear airfield (z = -1340) is walkable without BigWorld,
//  - Rear Airfield & Forward FARP landing rearm / repair (HP + all weapon holders),
//  - Rear Airfield CSAR rescue helicopter (HeliFerry out & back) + Forward FARP shuttle transfer.
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "combined_arms.h"
#include "steel_tide_support.h"
#include "strikes.h"
#include "edf_layout.h"
#include "edf/input_source.h"
#include "layout.h"
#include "memory.h"
#include "plugin_log.h"
#include "scene.h"
#include "campaign.h"
#include "worldmap.h"
#include "map.h"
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
#include "plugin_net.h"
#include "netprobe.h"
#include "vecmath.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include "i18n.h"

namespace crew {
namespace combined_arms {
void PublishHudGeometry(float width, float height, float scale) noexcept;
}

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
std::atomic<float> hudScreenW{1920.0f}, hudScreenH{1080.0f}, hudScreenScale{1.0f};

// Game-thread mission state.
bool active = false;
bool moveBoxWidened = false;
bool forwardField = false;
bool wideField = false;
SteelSupport steelSupport;
bool deployOpen = false;
bool deployed = false;
bool localReady = false;
Role localRole = Role::ground;
char localPuid[65]{"LOCAL"};
Roster roster{};
RearmState rearm{};
CsarState csar{};
FarpTransfer farpTransfer{};
ObjRef csarHeliRef{};
unsigned char* csarHeliPtr = nullptr;

// Speed measurement for the player's current vehicle.
ObjRef trackedVehRef{};
float trackedVehPos[3]{};
ULONGLONG trackedVehMs = 0;

// Edge-detection for mouse / keyboard while overlay or mission is active.
bool prevLButton = false;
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

bool IsCombinedArmsMission() noexcept {
    return GameContentId() == packs::kRange && worldmapui::CurrentMission() == kMissionRow;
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
    float bestDist = 180.0f;
    static void __fastcall Destroy(void*, unsigned) noexcept {}
    static void __fastcall Visit(void* self, unsigned char* o) noexcept {
        auto* f = static_cast<FindCsarHeli*>(self);
        if (!o || !Readable(o, kPosition + 12) || o[kDead]) return;
        if (!IsHelicopter(o)) return;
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
        }
    }
};

void* kFindCsarVtable[] = {reinterpret_cast<void*>(&FindCsarHeli::Destroy),
                           reinterpret_cast<void*>(&FindCsarHeli::Visit)};

unsigned char* ResolveCsarHeli() noexcept {
    if (csarHeliPtr && csarHeliRef.Is(csarHeliPtr)) {
        if (Readable(csarHeliPtr, kPosition + 12) && !csarHeliPtr[kDead]) return csarHeliPtr;
        csarHeliPtr = nullptr;
        csarHeliRef = ObjRef{};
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
        if (finder.best) {
            // Both packs use row 8. Bind the geometry of the actual pad
            // before the pilot leaves, and keep it after the helicopter dies.
            if (deployOpen && (finder.forward != forwardField || finder.wide != wideField)) {
                forwardField = finder.forward;
                wideField = finder.wide;
                moveBoxWidened = false;
                WidenPlainMoveArea();
            }
            csarHeliPtr = finder.best;
            csarHeliRef = ObjRef::Of(finder.best);
            HeliKeep(finder.best);
            Log("COMBINED_ARMS bound CSAR %p forwardField=%d", finder.best, forwardField);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return csarHeliPtr;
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
    if (deployed) return;
    const int slot = RoleSlotIndex(roster, localPuid, localRole);
    const SpawnPoint sp = DeployPoint(localRole, slot, forwardField, wideField);
    if (!TeleportHumanTo(human, sp.x, sp.z)) {
        Log("COMBINED_ARMS could not place player at (%.0f, %.0f)", sp.x, sp.z);
        return;
    }
    if (auto* rescue = ResolveCsarHeli(); rescue && At<int>(rescue, kTeam) == kTeamNeutral) {
        SetObjectTeam(rescue, 2);
        Log("COMBINED_ARMS rescue crew dispatched, team=%d", At<int>(rescue, kTeam));
    }
    deployed = true;
    deployOpen = false;
    holdsKeys.store(false, std::memory_order_relaxed);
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

bool ReadHudCursor(float* outX, float* outY) noexcept {
    const HWND w = edf::ForegroundWindow();
    DWORD pid = 0;
    if (!w || !GetWindowThreadProcessId(w, &pid) || pid != GetCurrentProcessId()) return false;
    POINT p{};
    RECT rc{};
    if (!GetCursorPos(&p) || !ScreenToClient(w, &p) || !GetClientRect(w, &rc)) return false;
    if (rc.right <= 0 || rc.bottom <= 0) return false;
    const float hw = hudScreenW.load(std::memory_order_relaxed);
    const float hh = hudScreenH.load(std::memory_order_relaxed);
    *outX = static_cast<float>(p.x) * (hw / static_cast<float>(rc.right));
    *outY = static_cast<float>(p.y) * (hh / static_cast<float>(rc.bottom));
    return true;
}

bool KeyPressedEdge(int idx, int vk) noexcept {
    const bool down = (edf::AsyncKey(vk) & 0x8000) != 0;
    const bool edge = down && !prevKeys[idx];
    prevKeys[idx] = down;
    return edge;
}

void StepPreDeployInput(unsigned char* human, float* cursorX, float* cursorY) noexcept {
    // MapHoldsKeys includes this very overlay. Its owner must still read input.
    const bool online = plugin_net::Ready();
    if (!online && InSession()) return;
    const bool host = !online || plugin_net::Host();
    const float hw = hudScreenW.load(std::memory_order_relaxed);
    const float hh = hudScreenH.load(std::memory_order_relaxed);
    const float hs = hudScreenScale.load(std::memory_order_relaxed);
    const MinimapLayout L = ComputeLayout(hw, hh, hs, forwardField, wideField);

    float mx = -1.0f, my = -1.0f;
    const bool hasCursor = ReadHudCursor(&mx, &my);
    *cursorX = mx;
    *cursorY = my;

    bool changed = false;
    // Keyboard shortcuts 1..6 pick roles; Space/Enter toggles ready / deploys.
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        if (KeyPressedEdge(i, '1' + i)) {
            localRole = static_cast<Role>(i);
            localReady = false;
            changed = true;
        }
    }
    const bool confirmKey = KeyPressedEdge(6, VK_RETURN) || KeyPressedEdge(7, VK_SPACE);

    const bool lDown = (edf::AsyncKey(VK_LBUTTON) & 0x8000) != 0;
    const bool lClick = lDown && !prevLButton;
    prevLButton = lDown;

    bool wantForce = false;
    bool wantConfirm = confirmKey;

    if (lClick && hasCursor) {
        const int hitRole = HitRole(L, mx, my);
        if (hitRole >= 0 && hitRole < static_cast<int>(Role::count)) {
            localRole = static_cast<Role>(hitRole);
            localReady = false;
            changed = true;
        } else if (InRect(L.readyBtn, mx, my)) {
            wantConfirm = true;
        } else if (online && host && InRect(L.forceBtn, mx, my)) {
            wantForce = true;
        }
    }

    if (wantConfirm) {
        if (!online) {
            localReady = true;
            UpsertMember(roster, localPuid, localRole, true);
            CommitDeploy(human);
            return;
        }
        localReady = !localReady;
        changed = true;
    }

    if (changed) {
        UpsertMember(roster, localPuid, localRole, localReady);
        SendLocalPick();
    }

    if (online && host) {
        if (wantForce || (static_cast<unsigned>(roster.count) == plugin_net::PeerCount()+1u && AllReady(roster))) {
            CommitDeploy(human);
        }
    } else if (online && roster.deployed) {
        CommitDeploy(human);
    }
}

void StepCsarHost(float dt) noexcept {
    unsigned char* const heli = ResolveCsarHeli();
    if (!heli) {
        StepCsar(csar, false, 0.0f, 0.0f, false, false, dt);
        return;
    }
    HeliKeep(heli);
    const float* hp = reinterpret_cast<const float*>(heli + kPosition);
    const bool grounded = HeliGrounded(heli) || GroundClearance(hp) < 4.0f;
    const bool pilotAboard = HasPlayerPassenger(heli);
    const CsarPhase before = csar.phase;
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

// --- plugin_net channel callbacks ('AFCA') ---
void NetUpdate(const CommandNetworkContext& c, std::uint64_t) noexcept {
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
    // Keep local solo state untouched; online roster refreshes on next mission tick.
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
    active = false;
    forwardField = false;
    wideField = false;
    steelSupport = {};
    moveBoxWidened = false;
    deployOpen = false;
    deployed = false;
    localReady = false;
    localRole = Role::ground;
    roster = Roster{};
    rearm = RearmState{};
    csar = CsarState{};
    farpTransfer = FarpTransfer{};
    csarHeliRef = ObjRef{};
    csarHeliPtr = nullptr;
    trackedVehRef = ObjRef{};
    trackedVehMs = 0;
    prevLButton = false;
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
        holdsKeys.store(true, std::memory_order_relaxed);
        Log("COMBINED_ARMS mission started: opening pre-deployment tactical minimap");
    }

    WidenPlainMoveArea();

    float cursorX = -1.0f, cursorY = -1.0f;
    if (deployOpen && human) {
        holdsKeys.store(true, std::memory_order_relaxed);
        // Bind the parked crew before it can drift out of the apron search.
        if (auto* parked = ResolveCsarHeli()) HeliKeep(parked);
        StepPreDeployInput(human, &cursorX, &cursorY);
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
        holdsKeys.store(false, std::memory_order_relaxed);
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
    snap.deployOpen = deployOpen;
    snap.online = plugin_net::Ready();
    snap.host = isAuthority;
    snap.localRole = localRole;
    snap.localReady = localReady;
    snap.roster = roster;
    snap.cursorX = cursorX;
    snap.cursorY = cursorY;
    snap.csarPhase = csar.phase;
    if (csarHeliPtr && csarHeliRef.Is(csarHeliPtr) && Readable(csarHeliPtr, kPosition + 12) && !csarHeliPtr[kDead]) {
        snap.csarHeliAlive = true;
        std::memcpy(snap.csarHeliPos, csarHeliPtr + kPosition, 12);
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
    c.update = &NetUpdate;
    c.joined = &NetJoined;
    c.reset = &NetReset;
    return c;
}

}  // namespace crew
