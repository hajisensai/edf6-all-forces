// The standalone game patches plugin.cpp installs at load, one .cpp each.
#pragma once
#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace crew {
// allclass.cpp: every class in every seat (ini AllClassesRide): the seat build's class mask widened, the ride pose's fallback.
bool InstallAllClassesRide() noexcept;
// fsbudget.cpp: CRI File System's loader pool (num_loaders: 130 as the game builds it, 0x60 + its caller's 0x22) raised
// by the model archives the spawn catalog can keep open (src/spawn_catalog_archives.h) before the library starts, so the
// test range's place panel catalog does not run it out. The other pools do not grow with open archives (fsbudget.cpp).
bool InstallFsLoaderBudget() noexcept;
// killcount.cpp: the battle record (戦績) also lists the EDF4.1 port's own kill counters (edf41_*KillCount, the
// installer's Mods/ETC/ACHIEVEMENT.SGO; docs/re/kill-counter-re.md): its row table moved to the plugin's, rows added.
bool InstallKillCounters() noexcept;
// The stock split missiles (MissileBullet02) split short of a big target's surface (splitmissile.cpp).
bool InstallSplitMissiles() noexcept;
// Support units (SupportUnitBullet01) stick to allies (supportunit.cpp): the ctor's pass-through-allies byte cleared
// while the ini's SupportUnitOnAllies is on (set by every config load).
bool InstallSupportUnitOnAllies() noexcept;
void SetSupportUnitOnAllies(bool on) noexcept;
// The stock route guide strip (RouteGuide) drawn along the navmesh route's corners (route_guide.cpp).
bool InstallRouteGuide() noexcept;
bool InstallGuidance() noexcept;   // guidance.cpp: the stock homing rounds' steering calls
// The game's glyph cache under one lock (glyphs.cpp): its threads lost glyphs and showed one character as another.
bool InstallGlyphLock() noexcept;
bool InstallBodyBox() noexcept;                    // body_box.cpp: before InstallMissiles and InstallJets
// body_box.cpp: physics body (wrapper) `body`'s world box, min xyz then max xyz; false without one
bool BodyWorldBox(const void* body,float* box) noexcept;
// The same along the way a body lies on the level (x, z), and that way (body_box.cpp).
bool BodyLevelAxis(const void* body,float* axis) noexcept;
bool BodyBoxAlong(const void* body,const float* axis,float* box) noexcept;
// physics.cpp: stock EDF6 physics defects, patched at load (needs a game restart to toggle)
bool InstallPhysics() noexcept;
// body_quality.cpp: ragdolls and the car chassis moved to hknp body qualities that cast (ini BodyQualityUpgrade, live).
// InstallBodyQuality from InstallPhysics; SetBodyQuality from every config load; BodyQualityFrame once a frame
// (FrameRelease: the world's quality library checked once a world); BodyQualityChassis from the car step's setLinVel.
bool InstallBodyQuality() noexcept;
void SetBodyQuality(bool on,int ragdoll,int chassis,bool flip) noexcept;
void BodyQualityFrame() noexcept;
void BodyQualityChassis(void* wrapper) noexcept;
}  // namespace crew
