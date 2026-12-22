// Combined Arms Plain Assault mission runtime (EDF6/EDF6TR_COMBINED_ARMS):
//  - Pre-deployment tactical minimap (solo & multiplayer),
//  - Rear Airfield & Forward FARP landing rearm / repair,
//  - Rear Airfield CSAR rescue helicopter & Forward FARP shuttle transfer.
#pragma once
#include "combined_arms_logic.h"
#include "plugin_net_logic.h"

namespace crew {
// Extra transit time only for mission aircraft on the extended map.
unsigned CombinedArmsTransitSeconds() noexcept;
namespace combined_arms { void PublishHudGeometry(float width,float height,float scale) noexcept; }

// HUD snapshot published once per frame on the game thread, read lock-free via SRWLOCK on the draw thread.
struct CombinedArmsHudSnapshot {
    bool active = false;                 // currently in EDF6TR_COMBINED_ARMS
    bool forwardField = false;           // North-facing runway on the expanded plain
    bool wide = false;
    bool fuelOnly = false;
    combined_arms::Guidance guidance{};
    bool deployOpen = false;             // pre-deployment tactical minimap is open
    bool online = false;                 // in a room with others (their handshake may still be running: !linked)
    bool linked = false;
    bool host = false;
    combined_arms::Role localRole = combined_arms::Role::ground;
    bool localReady = false;
    combined_arms::Roster roster{};

    // The pointer in HUD screen space while deployOpen (< 0: not drawn, the pad in use), the target lit and the one held
    // down (combined_arms_logic.h HitTarget, -1 none)
    float cursorX = -1.0f, cursorY = -1.0f;
    bool pad = false;
    int hot = -1, pressed = -1;

    // In-mission Airfield / FARP rearm & repair indicator
    combined_arms::RearmStatus rearmStatus = combined_arms::RearmStatus::idle;
    float rearmProgress = 0.0f;
    bool rearmAtFarp = false;

    // World cues for pilots / stranded players
    bool inAirVehicle = false;
    bool inHeli = false;
    bool onFoot = false;
    bool alive = false;
    bool inFarp = false;
    bool inAirfield = false;
    float playerPos[3]{};

    // CSAR rescue helicopter & FARP shuttle transfer state
    combined_arms::CsarPhase csarPhase = combined_arms::CsarPhase::idle;
    bool csarHeliAlive = false;
    float csarHeliPos[3]{};
    bool farpTransferActive = false;
    float farpTransferProgress = 0.0f;

    // Transient status banner (e.g. "装填与维修完成" / "搜救直升机已起飞")
    wchar_t banner[128]{};
    unsigned long long bannerUntilMs = 0;
};

bool InstallCombinedArms() noexcept;
void ResetCombinedArms() noexcept;
bool IsCombinedArmsMission() noexcept;  // the mission picked, from before its map loads
bool SteelTideActive() noexcept;
void CombinedArmsTick() noexcept;
bool CombinedArmsHoldsKeys() noexcept;
bool CombinedArmsHudState(CombinedArmsHudSnapshot* out) noexcept;
plugin_net::Channel CombinedArmsNetChannel() noexcept;

}  // namespace crew
