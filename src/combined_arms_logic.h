// Pure logic for the Combined Arms Plain Assault mission (EDF6/EDF6TR_COMBINED_ARMS, row 8 of the test range pack):
//  - Rear Airfield & Forward FARP geometry (matches tools/combined_arms_mission.py),
//  - Pre-deployment tactical minimap layout, world-to-map projection and hit-testing,
//  - Multiplayer deployment & CSAR wire protocol (plugin_net channel 'AFCA', version 1),
//  - Airfield / FARP landing rearm & repair state machine,
//  - Rear Airfield CSAR rescue helicopter & Forward FARP shuttle transfer state machines.
// Pure C++17 (no Windows / game headers); covered offline by tests/combined_arms_test.cpp.
#pragma once
#include "wire.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace crew::combined_arms {

// Fixed row inside packs::kRange (content id 68): row 0 = RANGE_ROW, rows 1..7 = PVP_ROWS, row 8 = COMBINED_ARMS.
constexpr int kMissionRow = 8;
constexpr int kMaxMembers = 8;

// --- Battlefield geometry on IG_HEIGEN601 (matches tools/combined_arms_mission.py) ---
// Map extents displayed on the pre-deployment tactical minimap (world X, Z in metres).
constexpr float kMapMinX = -2100.0f, kMapMaxX = 2100.0f;
constexpr float kMapMinZ = -4250.0f, kMapMaxZ = 2100.0f;

// Rear Airfield: runway along z = -1240 (x in [-400, +400]), apron along z = -1320.
constexpr float kAirfieldMinX = -440.0f, kAirfieldMaxX = 440.0f;
constexpr float kAirfieldMinZ = -1400.0f, kAirfieldMaxZ = -1160.0f;
constexpr float kRunwayCenterX = 0.0f, kRunwayCenterZ = -1240.0f;
constexpr float kRunwayHalfLen = 400.0f, kRunwayHalfWid = 40.0f;
constexpr float kCsarPadX = 280.0f, kCsarPadZ = -1320.0f;
constexpr float kAirfieldReturnX = -80.0f, kAirfieldReturnZ = -1345.0f;

// Forward Staging / FARP: ground vehicles on west/center, helicopters on east FARP pad.
constexpr float kFarpMinX = 75.0f, kFarpMaxX = 285.0f;
constexpr float kFarpMinZ = -460.0f, kFarpMaxZ = -325.0f;
constexpr float kFarpCenterX = 180.0f, kFarpCenterZ = -390.0f;
constexpr float kForwardCenterX = -50.0f, kForwardCenterZ = -395.0f;

// Steel Tide's paved apron, runway and parallel taxiway. The basic test
// pack without the landship map still uses the plain's original geometry.
constexpr float kFieldHeight = 16.0f;
constexpr float kFieldPadX = 120.0f, kFieldPadZ = -3260.0f;
constexpr float kStripX = 320.0f, kStripZ = -2380.0f, kStripLength = 1600.0f, kStripWidth = 104.0f;
constexpr float kApronMinX = 55.0f, kApronMaxX = 555.0f;
constexpr float kApronMinZ = -3540.0f, kApronMaxZ = -3180.0f;
constexpr float kRearShift = -6000.0f, kForwardZ = -3000.0f;
constexpr float Shift(bool wide) noexcept { return wide ? kRearShift : 0.0f; }
constexpr bool InRefuelStrip(float x, float z, bool wide) noexcept {
    return wide && x >= 265.0f && x <= 375.0f && z >= kForwardZ-400 && z <= kForwardZ+400;
}
constexpr bool InAirfield(float x, float z, bool forward = false, bool wide = false) noexcept {
    if (forward) {
        z -= Shift(wide);
        return (x >= kApronMinX && x <= kApronMaxX && z >= kApronMinZ && z <= kApronMaxZ) ||
               (x >= 230.0f && x <= 490.0f && z >= kApronMaxZ && z <= kStripZ + kStripLength * .5f);
    }
    return x >= kAirfieldMinX && x <= kAirfieldMaxX && z >= kAirfieldMinZ && z <= kAirfieldMaxZ;
}
constexpr bool InFarp(float x, float z) noexcept {
    return x >= kFarpMinX && x <= kFarpMaxX && z >= kFarpMinZ && z <= kFarpMaxZ;
}
inline float Dist2D(float ax, float az, float bx, float bz) noexcept {
    const float dx = ax - bx, dz = az - bz;
    return std::sqrt(dx * dx + dz * dz);
}

// --- Pre-deployment roles (chosen on the opening tactical minimap) ---
enum class Role : std::uint8_t {
    ground = 0,          // Forward Staging: tanks, APC, AA, infantry
    heli = 1,            // Forward FARP: attack / transport helicopters (counted as ground forces)
    fighter = 2,         // Rear Airfield: fighter jets (runway takeoff)
    strike = 3,          // Rear Airfield: strike jets (runway takeoff)
    gunshipPilot = 4,    // Rear Airfield: AC-130 gunship pilot (runway takeoff)
    gunshipGunner = 5,   // Rear Airfield: AC-130 gunship side gunner
    count = 6
};

struct Guidance { float distance; bool shortStrip, lowFuel; };
inline Guidance Guide(float x, float z, float speed, float fuelSeconds, bool forward, bool wide) noexcept {
    const float home = forward ? Dist2D(x,z,kStripX,kStripZ+Shift(wide)) : Dist2D(x,z,kRunwayCenterX,kRunwayCenterZ);
    const float strip = Dist2D(x,z,kStripX,kForwardZ);
    const bool useStrip = wide && strip < home;
    const float distance = useStrip ? strip : home;
    // A stopped aircraft still has a useful return estimate. Ignore unknown burn rates.
    const float cruise = speed > 60.0f ? speed : 180.0f;
    return {distance, useStrip, fuelSeconds >= 0 && fuelSeconds * cruise < distance * 1.3f};
}

constexpr bool ValidRole(std::uint8_t r) noexcept { return r < static_cast<std::uint8_t>(Role::count); }
constexpr bool IsAirRole(Role r) noexcept {
    return r == Role::fighter || r == Role::strike || r == Role::gunshipPilot || r == Role::gunshipGunner;
}

struct SpawnPoint { float x, z; };

// Deployment coordinates for each role; `slot` spreads multiple players picking the same role cleanly.
inline SpawnPoint DeployPoint(Role r, int slot, bool forward = false, bool wide = false) noexcept {
    const float s = static_cast<float>(slot < 0 ? 0 : (slot > 7 ? 7 : slot));
    const float dx = (slot % 2 == 0 ? 1.0f : -1.0f) * static_cast<float>((slot + 1) / 2) * 8.0f;
    if (forward && IsAirRole(r)) {
        // Stand beside each aircraft's boarding locator, outside the wing.
        const float queue = 2.5f * static_cast<float>(slot / 2) - Shift(wide);
        if (r == Role::fighter) return {(slot % 2 ? 366.0f : 320.0f) + 7.2f, -3386.5f - queue};
        if (r == Role::strike) return {(slot % 2 ? 218.0f : 270.0f) + 9.5f, -3386.5f - queue};
        return {461.5f, -3388.2f + Shift(wide) - 2.5f*s - (r == Role::gunshipGunner ? 1.25f : 0.0f)};
    }
    switch (r) {
    case Role::ground:        return {-60.0f + dx, -420.0f - (s * 1.5f)};
    case Role::heli:          return {165.0f + dx, -420.0f - (s * 1.5f)};
    case Role::fighter:       return {-180.0f + dx, -1342.0f};
    case Role::strike:        return {-10.0f + dx, -1342.0f};
    case Role::gunshipPilot:  return {136.0f + dx * 0.5f, -1342.0f};
    case Role::gunshipGunner: return {154.0f + dx * 0.5f, -1342.0f};
    default:                  return {-60.0f, -420.0f};
    }
}

// --- Pre-deployment minimap layout & hit-testing (shared by draw and mouse click) ---
struct Rect { float x0, y0, x1, y1; };
inline bool InRect(const Rect& r, float x, float y) noexcept {
    return x >= r.x0 && x <= r.x1 && y >= r.y0 && y <= r.y1;
}

struct MinimapLayout {
    Rect panel;        // outer modal box
    Rect map;          // tactical map canvas (north = +Z at top, east = -X at right per hud_map.cpp)
    Rect roleBtn[static_cast<int>(Role::count)];
    Rect readyBtn;
    Rect forceBtn;     // host-only immediate deploy button in multiplayer
    float pinX[static_cast<int>(Role::count)];
    float pinY[static_cast<int>(Role::count)];
    float pinRadius;
};

inline void WorldToMap(const Rect& m, float wx, float wz, float* sx, float* sy, bool wide = false) noexcept {
    // Match hud_map.cpp convention: north is +Z (up on screen), east is -X (right on screen).
    const float u = (kMapMaxX - wx) / (kMapMaxX - kMapMinX);
    const float v = (kMapMaxZ - wz) / (kMapMaxZ - kMapMinZ - Shift(wide));
    const float cu = u < 0.0f ? 0.0f : (u > 1.0f ? 1.0f : u);
    const float cv = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    *sx = m.x0 + cu * (m.x1 - m.x0);
    *sy = m.y0 + cv * (m.y1 - m.y0);
}

inline MinimapLayout ComputeLayout(float screenW, float screenH, float s, bool forward = false, bool wide = false) noexcept {
    MinimapLayout L{};
    const float pw = (screenW * 0.78f < 1040.0f * s) ? screenW * 0.78f : 1040.0f * s;
    const float ph = (screenH * 0.78f < 680.0f * s) ? screenH * 0.78f : 680.0f * s;
    L.panel = {(screenW - pw) * 0.5f, (screenH - ph) * 0.5f, (screenW + pw) * 0.5f, (screenH + ph) * 0.5f};

    const float pad = 20.0f * s;
    const float headerH = 54.0f * s;
    const float sideW = 310.0f * s;
    L.map = {L.panel.x0 + pad, L.panel.y0 + headerH, L.panel.x1 - sideW - pad * 1.5f, L.panel.y1 - pad};

    const float rx0 = L.map.x1 + pad;
    const float rx1 = L.panel.x1 - pad;
    const float btnH = 54.0f * s;
    const float gap = 8.0f * s;
    float y = L.map.y0 + 26.0f * s;
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        L.roleBtn[i] = {rx0, y, rx1, y + btnH};
        y += btnH + gap;
    }

    const float readyH = 48.0f * s;
    L.readyBtn = {rx0, L.panel.y1 - pad - readyH, rx1, L.panel.y1 - pad};
    L.forceBtn = {rx0, L.readyBtn.y0 - gap - 40.0f * s, rx1, L.readyBtn.y0 - gap};

    L.pinRadius = 18.0f * s;
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        const SpawnPoint sp = DeployPoint(static_cast<Role>(i), 0, forward, wide);
        WorldToMap(L.map, sp.x, sp.z, &L.pinX[i], &L.pinY[i], wide);
        // The two gunship seats are only 18 m apart in the world. Fan out
        // the pick targets without changing anyone's actual boarding point.
        const float spread = (L.map.x1 - L.map.x0) * 0.16f;
        L.pinX[i] = (L.map.x0 + L.map.x1) * 0.5f +
                    (i < 2 ? 0.5f - static_cast<float>(i) : 3.5f - static_cast<float>(i)) * spread;
        if (i >= 2) L.pinY[i] = L.map.y1 - 3.2f * L.pinRadius;
    }
    return L;
}

// A map pin's box, drawn and clicked alike.
inline Rect PinRect(const MinimapLayout& L, int i) noexcept {
    return {L.pinX[i] - 1.2f * L.pinRadius, L.pinY[i] - 1.12f * L.pinRadius,
            L.pinX[i] + 1.2f * L.pinRadius, L.pinY[i] + 1.12f * L.pinRadius};
}

// Returns role index [0..count-1] if (mx, my) hits a map pin or side role card, else -1.
inline int HitRole(const MinimapLayout& L, float mx, float my) noexcept {
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        if (InRect(L.roleBtn[i], mx, my)) return i;
    }
    for (int i = 0; i < static_cast<int>(Role::count); ++i) {
        if (InRect(PinRect(L, i), mx, my)) return i;
    }
    return -1;
}

// What can be picked on the panel: a role (its index), the ready button, the host's force button.
constexpr int kTargetReady = static_cast<int>(Role::count), kTargetForce = kTargetReady + 1;
inline int HitTarget(const MinimapLayout& L, bool host, float mx, float my) noexcept {
    if (InRect(L.readyBtn, mx, my)) return kTargetReady;
    if (host && InRect(L.forceBtn, mx, my)) return kTargetForce;
    return HitRole(L, mx, my);
}
// The pad's focus a step down (dir 1) or up (-1) the right-hand column: roles, force (the host's), ready.
inline int StepFocus(int focus, int dir, bool host) noexcept {
    const int last = host ? kTargetReady + 1 : kTargetReady;
    int row = focus == kTargetForce ? (host ? kTargetReady : last) : focus == kTargetReady ? last : focus;
    row += dir;
    row = row < 0 ? 0 : row > last ? last : row;
    return row < kTargetReady ? row : row == last ? kTargetReady : kTargetForce;
}
// A shortcut key counts only alone: Alt+Tab, Alt+Enter, Ctrl+1 are not this panel's.
inline bool ShortcutKeys(bool front, bool ctrl, bool alt) noexcept { return front && !ctrl && !alt; }

// The game captures and recentres the system cursor. Use its own relative
// movement in HUD pixels, just like the command map. A click is a press and
// its release on the same target, begun with the window already in front.
struct DeployPointer {
    float x=-1.f,y=-1.f,w=0.f,h=0.f;
    bool held=false,focused=false;
    int hot=-1,pressed=-1;   // the target under the pointer; the one the button went down on, until it is let go
    // The target clicked this frame, -1 none.
    int Move(const MinimapLayout& layout,bool host,float width,float height,bool front,float dx,float dy,bool left) noexcept {
        if(!front || width<=100.f || height<=100.f) { focused=false;held=false;hot=pressed=-1;return -1; }
        if(!w || !h) {
            x=(layout.readyBtn.x0+layout.readyBtn.x1)*.5f;
            y=(layout.readyBtn.y0+layout.readyBtn.y1)*.5f;
        } else if(w!=width || h!=height) {
            x*=width/w;y*=height/h;
        }
        w=width;h=height;
        if(focused && std::isfinite(dx) && std::isfinite(dy)) {
            const float gain=h/1080.f;
            x=std::fmax(0.f,std::fmin(w-1.f,x+gain*dx));
            y=std::fmax(0.f,std::fmin(h-1.f,y+gain*dy));
        }
        hot=HitTarget(layout,host,x,y);
        if(focused && left && !held)pressed=hot;
        int clicked=-1;
        if(!left) { if(held && hot==pressed)clicked=pressed;pressed=-1; }
        held=left;focused=true;
        return clicked;
    }
};

// Who the deployment is agreed with. plugin_net::Ready() alone cannot tell: it is false offline, for a host alone in
// its online room (no peer to send to), and while the room's handshake is still running.
enum class DeployLink : std::uint8_t {
    solo,      // nobody to wait for: this player's confirmation deploys
    waiting,   // others in the room, not heard yet: the panel works, the pick goes out once they are
    online     // the host's roster decides
};
constexpr DeployLink LinkOf(bool inSession, bool ready, bool loneHost, bool shut) noexcept {
    return ready ? DeployLink::online : !inSession || loneHost || shut ? DeployLink::solo : DeployLink::waiting;
}
// Whether this machine deploys now. `everyone`: the roster holds every member of the room, all ready.
constexpr bool DeployNow(DeployLink link, bool host, bool localReady, bool force, bool everyone, bool told) noexcept {
    return link == DeployLink::solo ? localReady : link == DeployLink::online && (host ? force || everyone : told);
}

// --- Rearm & Repair state machine ---
enum class RearmStatus : std::uint8_t { idle, working, completed, cooldown };

struct RearmState {
    float progress = 0.0f;    // [0..1]
    float cooldown = 0.0f;    // seconds before next rearm can start
    bool atFarp = false;
    RearmStatus status = RearmStatus::idle;
};

constexpr float kAirfieldRearmSec = 7.0f;
constexpr float kFarpRearmSec = 5.0f;
constexpr float kRearmCooldownSec = 8.0f;
constexpr float kJetRearmMaxSpeed = 10.0f;
constexpr float kHeliRearmMaxSpeed = 6.0f;

// `isHeli`: helicopters may rearm at Forward FARP or Rear Airfield; fixed-wing & gunship ONLY at Rear Airfield.
inline RearmStatus StepRearm(RearmState& st, float x, float z, bool isHeli, bool grounded, float speed,
                             bool needsSupply, float dt, bool forward = false, bool wide = false) noexcept {
    if (dt < 0.0f || dt > 1.0f) dt = 0.0f;
    if (st.cooldown > 0.0f) {
        st.cooldown -= dt;
        if (st.cooldown < 0.0f) st.cooldown = 0.0f;
    }
    const bool inAirfield = InAirfield(x, z, forward, wide) || (!isHeli && InRefuelStrip(x, z, wide));
    const bool inFarp = isHeli && InFarp(x, z);
    const bool inZone = inAirfield || inFarp;
    const float maxSpd = isHeli ? kHeliRearmMaxSpeed : kJetRearmMaxSpeed;

    if (!inZone || !grounded || speed > maxSpd || !needsSupply) {
        st.progress = 0.0f;
        st.atFarp = inFarp;
        st.status = (inZone && st.cooldown > 0.0f) ? RearmStatus::cooldown : RearmStatus::idle;
        return st.status;
    }
    if (st.cooldown > 0.0f) {
        st.progress = 0.0f;
        st.atFarp = inFarp;
        st.status = RearmStatus::cooldown;
        return st.status;
    }
    const float dur = inFarp ? kFarpRearmSec : kAirfieldRearmSec;
    st.atFarp = inFarp;
    st.progress += dt / dur;
    if (st.progress >= 1.0f) {
        st.progress = 0.0f;
        st.cooldown = kRearmCooldownSec;
        st.status = RearmStatus::completed;
        return st.status;
    }
    st.status = RearmStatus::working;
    return st.status;
}

// --- CSAR Rescue Helicopter state machine ---
enum class CsarPhase : std::uint8_t {
    idle = 0,       // parked at rear airfield waiting for call
    inbound = 1,    // flying from rear airfield to stranded pilot
    waiting = 2,    // landed near stranded pilot, waiting for them to board
    returning = 3,  // pilot aboard, flying back to rear airfield pad
    arrived = 4     // landed at rear airfield pad, waiting for pilot to disembark
};

struct CsarState {
    CsarPhase phase = CsarPhase::idle;
    float targetX = 0.0f, targetY = 0.0f, targetZ = 0.0f;
    float waitSec = 0.0f;
    char requesterPuid[65]{};
};

constexpr float kCsarLandNear = 70.0f;      // m: close enough to pickup / dropoff
constexpr float kCsarWaitTimeout = 90.0f;   // s: abort pickup if nobody boards
constexpr float kCsarDisembarkTimeout = 15.0f;

inline bool RequestCsar(CsarState& st, float px, float py, float pz, const char* puid, bool forward = false, bool wide = false) noexcept {
    if (st.phase != CsarPhase::idle) return false;
    if (InAirfield(px, pz, forward, wide)) return false;
    st.phase = CsarPhase::inbound;
    st.targetX = px; st.targetY = py; st.targetZ = pz;
    st.waitSec = 0.0f;
    std::memset(st.requesterPuid, 0, sizeof(st.requesterPuid));
    if (puid) {
        const std::size_t n = std::strlen(puid);
        std::memcpy(st.requesterPuid, puid, n < 64 ? n : 64);
    }
    return true;
}

inline void StepCsar(CsarState& st, bool heliAlive, float hx, float hz, bool heliGrounded,
                     bool pilotAboard, float dt, bool forward = false, bool wide = false) noexcept {
    if (dt < 0.0f || dt > 1.0f) dt = 0.0f;
    if (!heliAlive) {
        st = CsarState{};
        return;
    }
    switch (st.phase) {
    case CsarPhase::idle:
        break;
    case CsarPhase::inbound:
        if (pilotAboard) {
            st.phase = CsarPhase::returning;
            st.waitSec = 0.0f;
        } else if (heliGrounded && Dist2D(hx, hz, st.targetX, st.targetZ) <= kCsarLandNear) {
            st.phase = CsarPhase::waiting;
            st.waitSec = 0.0f;
        }
        break;
    case CsarPhase::waiting:
        if (pilotAboard) {
            st.phase = CsarPhase::returning;
            st.waitSec = 0.0f;
        } else {
            st.waitSec += dt;
            if (st.waitSec >= kCsarWaitTimeout) {
                st.phase = CsarPhase::returning;   // fly back to rear airfield pad
                st.waitSec = 0.0f;
            }
        }
        break;
    case CsarPhase::returning:
        if (heliGrounded && Dist2D(hx, hz, forward ? kFieldPadX : kCsarPadX,
                                    forward ? kFieldPadZ + Shift(wide) : kCsarPadZ) <= kCsarLandNear) {
            st.phase = pilotAboard ? CsarPhase::arrived : CsarPhase::idle;
            st.waitSec = 0.0f;
        }
        break;
    case CsarPhase::arrived:
        if (!pilotAboard) {
            st = CsarState{};
        } else {
            st.waitSec += dt;
            if (st.waitSec >= kCsarDisembarkTimeout) {
                st = CsarState{};
            }
        }
        break;
    }
}

// --- Forward FARP Shuttle Transfer (alive player on foot inside FARP -> Rear Airfield apron) ---
struct FarpTransfer {
    bool active = false;
    float progress = 0.0f;   // [0..1]
};

constexpr float kFarpTransferSec = 5.0f;

// Returns true on the frame transfer completes. Strictly requires alive & on foot inside FARP.
inline bool StepFarpTransfer(FarpTransfer& ft, bool alive, bool onFoot, float x, float z, float dt) noexcept {
    if (dt < 0.0f || dt > 1.0f) dt = 0.0f;
    if (!ft.active) return false;
    if (!alive || !onFoot || !InFarp(x, z)) {
        ft = FarpTransfer{};
        return false;
    }
    ft.progress += dt / kFarpTransferSec;
    if (ft.progress >= 1.0f) {
        ft = FarpTransfer{};
        return true;
    }
    return false;
}

// --- Multiplayer Roster & Wire Protocol (plugin_net channel 'AFCA', version 1) ---
constexpr std::uint32_t kNetMagic = 0x41434641u;   // "AFCA"
constexpr std::uint32_t kNetVersion = 1;

enum class MsgKind : std::uint8_t {
    pick = 1,          // client -> host: local player's role + ready flag
    state = 2,         // host -> all: full deployment roster + deployed flag + CSAR phase
    worm = 4,          // host -> all: mechanical worm, complete scene-relative snapshot
    csarRequest = 3,   // client -> host: request rear airfield rescue helicopter at (x,y,z)
};

struct Member {
    char puid[65]{};
    Role role = Role::ground;
    bool ready = false;
};

struct Roster {
    bool deployed = false;
    CsarPhase csarPhase = CsarPhase::idle;
    float csarTarget[3]{};
    std::uint8_t count = 0;
    Member members[kMaxMembers]{};
};

inline bool UpsertMember(Roster& r, const char* puid, Role role, bool ready) noexcept {
    if (!puid || !puid[0] || !ValidRole(static_cast<std::uint8_t>(role))) return false;
    for (int i = 0; i < r.count; ++i) {
        if (std::strcmp(r.members[i].puid, puid) == 0) {
            r.members[i].role = role;
            r.members[i].ready = ready;
            return true;
        }
    }
    if (r.count >= kMaxMembers) return false;
    Member& m = r.members[r.count++];
    m = Member{};
    const std::size_t n = std::strlen(puid);
    std::memcpy(m.puid, puid, n < 64 ? n : 64);
    m.role = role;
    m.ready = ready;
    return true;
}

inline int FindMember(const Roster& r, const char* puid) noexcept {
    if (!puid || !puid[0]) return -1;
    for (int i = 0; i < r.count; ++i) {
        if (std::strcmp(r.members[i].puid, puid) == 0) return i;
    }
    return -1;
}

inline bool AllReady(const Roster& r) noexcept {
    if (r.count == 0) return false;
    for (int i = 0; i < r.count; ++i) {
        if (!r.members[i].ready) return false;
    }
    return true;
}

inline int RoleSlotIndex(const Roster& r, const char* puid, Role role) noexcept {
    int slot = 0;
    for (int i = 0; i < r.count; ++i) {
        if (puid && std::strcmp(r.members[i].puid, puid) == 0) return slot;
        if (r.members[i].role == role) ++slot;
    }
    return slot;
}

inline bool OwnedPacket(const void* bytes, std::size_t size) noexcept {
    return size >= 8 && wire::HeadWord(bytes, size, 0) == kNetMagic && wire::HeadWord(bytes, size, 1) == kNetVersion;
}

inline std::size_t EncodePick(Role role, bool ready, void* buf, std::size_t cap) noexcept {
    wire::Writer w(buf, cap);
    w.U32(kNetMagic).U32(kNetVersion).U8(static_cast<std::uint8_t>(MsgKind::pick))
     .U8(static_cast<std::uint8_t>(role)).U8(ready ? 1u : 0u);
    return w.Ok() ? w.Used() : 0;
}

inline bool DecodePick(const void* buf, std::size_t size, Role* role, bool* ready) noexcept {
    if (!OwnedPacket(buf, size)) return false;
    wire::Reader r(buf, size);
    r.U32(); r.U32();
    if (r.U8() != static_cast<std::uint8_t>(MsgKind::pick)) return false;
    const std::uint8_t rv = r.U8();
    const std::uint8_t rd = r.U8();
    if (!r.Ok() || !ValidRole(rv) || rd > 1) return false;
    *role = static_cast<Role>(rv);
    *ready = rd != 0;
    return true;
}

inline std::size_t EncodeCsarRequest(float x, float y, float z, void* buf, std::size_t cap) noexcept {
    wire::Writer w(buf, cap);
    w.U32(kNetMagic).U32(kNetVersion).U8(static_cast<std::uint8_t>(MsgKind::csarRequest))
     .F(x).F(y).F(z);
    return w.Ok() ? w.Used() : 0;
}

inline bool DecodeCsarRequest(const void* buf, std::size_t size, float* x, float* y, float* z) noexcept {
    if (!OwnedPacket(buf, size)) return false;
    wire::Reader r(buf, size);
    r.U32(); r.U32();
    if (r.U8() != static_cast<std::uint8_t>(MsgKind::csarRequest)) return false;
    const float fx = r.F(), fy = r.F(), fz = r.F();
    if (!r.Ok()) return false;
    *x = fx; *y = fy; *z = fz;
    return true;
}

inline std::size_t EncodeState(const Roster& st, void* buf, std::size_t cap) noexcept {
    if (st.count > kMaxMembers) return 0;
    wire::Writer w(buf, cap);
    w.U32(kNetMagic).U32(kNetVersion).U8(static_cast<std::uint8_t>(MsgKind::state))
     .U8(st.deployed ? 1u : 0u)
     .U8(static_cast<std::uint8_t>(st.csarPhase))
     .U8(st.count)
     .V3(st.csarTarget);
    for (int i = 0; i < st.count; ++i) {
        w.Bytes(st.members[i].puid, 65)
         .U8(static_cast<std::uint8_t>(st.members[i].role))
         .U8(st.members[i].ready ? 1u : 0u);
    }
    return w.Ok() ? w.Used() : 0;
}

inline bool DecodeState(const void* buf, std::size_t size, Roster* out) noexcept {
    if (!OwnedPacket(buf, size) || !out) return false;
    wire::Reader r(buf, size);
    r.U32(); r.U32();
    if (r.U8() != static_cast<std::uint8_t>(MsgKind::state)) return false;
    Roster next{};
    const std::uint8_t dep = r.U8();
    const std::uint8_t ph = r.U8();
    const std::uint8_t cnt = r.U8();
    if (dep > 1 || ph > static_cast<std::uint8_t>(CsarPhase::arrived) || cnt > kMaxMembers) return false;
    next.deployed = dep != 0;
    next.csarPhase = static_cast<CsarPhase>(ph);
    next.count = cnt;
    next.csarTarget[0] = r.F(); next.csarTarget[1] = r.F(); next.csarTarget[2] = r.F();
    for (int i = 0; i < cnt; ++i) {
        r.Bytes(next.members[i].puid, 65);
        next.members[i].puid[64] = 0;
        const std::uint8_t rv = r.U8();
        const std::uint8_t rd = r.U8();
        if (!ValidRole(rv) || rd > 1) return false;
        next.members[i].role = static_cast<Role>(rv);
        next.members[i].ready = rd != 0;
    }
    if (!r.Ok()) return false;
    *out = next;
    return true;
}

}  // namespace crew::combined_arms
