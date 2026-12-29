// map.cpp: the map view (docs/manual 地图, docs/re/camera-re.md §8): M (ini MapKey) or a pad button (MapButton, XInput bits)
// lifts the player's camera into an overhead view of the real 3D world that the mouse / stick pans and turns and the
// wheel zooms (200 m to 3 km), the player's controls held while it is open; hud.cpp draws its marks over it.
#pragma once
#include <Windows.h>
#include <cstdint>

namespace crew {
// What a mark on the map is: its side and kind (the pin's icon). `lock` is a weapon's lock point (no unit of its own).
enum class MapKind : std::uint8_t { squad, ally, vehicle, air, carrier, enemy, enemyAir, marker, lock };
// A unit's flags: a large enemy (its HP bar shown), the nearest enemy, a lock still acquiring (kind lock), a flying
// small enemy (its dot hollow), nobody in it (a vehicle or aircraft of team 5: drawn dimmer, map_marks.h), a helicopter
// (kind air: its rotor's ring in place of the wings).
constexpr std::uint8_t kMapLarge=1,kMapNearest=2,kMapAcquiring=4,kMapFlying=8,kMapEmpty=16,kMapRotor=32;
// A unit: where it is, the ground under it (an aircraft's stem goes down to it; else its own height), its level heading
// (0, 0: none), its HP share (<0: not shown).
// `of`: what it is (an objective marker's object; 0 for the others), for the HUD's world label on it to keep its facing by.
struct MapUnit { float pos[3],ground,dir[2],hp; MapKind kind; std::uint8_t flags; std::uint64_t of=0; };
constexpr int kMapUnits=384;
// The enemies (the user, 2026-10-06: "large ones first; the small ones need no 3D"): every large one a pin of its own
// (kMapUnits' kind enemy / enemyAir, flag kMapLarge), at most kMapLargeEnemies, the highest HP max first; every small
// one a flat dot (no pin, no ray of its own), at most kMapDots, the nearest first (map.cpp Enemies).
constexpr int kMapLargeEnemies=64,kMapDots=1024;
struct MapDot { float pos[3]; std::uint8_t flags; };   // kMapFlying, kMapNearest
// The map as the game thread last published it, for the draw: the view (its focus on the ground, heading, pitch down,
// height), the player and what the map marks.
struct MapReadout {
    std::uintptr_t ownerHumanKey=0; // opaque match to the HUD pass owner, never dereferenced by the draw
    bool pad;                  // the last input was a pad's (the help line shows its buttons)
    bool follow;               // the focus follows the player (until panned; Space / A again)
    bool commander,watchCommander;
    float focus[3],yaw,pitch,height;
    float me[3],meDir[3];      // the player (or the vehicle they ride): where, its level heading
    int count;
    MapUnit unit[kMapUnits];
    int dots;
    MapDot dot[kMapDots];
    int mapKey,mapButton;      // the keys as the ini has them (the help line)
};
bool InstallMap() noexcept;    // at load: the input hold, the camera hook, the objective markers' hooks
void ResetMap() noexcept;      // mission.cpp MissionStart: the map closed
// mission.cpp ReleaseGroupHook (the scene's end): every key hold of the mission's views (MapHoldsKeys) let go with it.
void MapSceneOver() noexcept;
// The map is open now (wall clock fresh): `out` its readout. The draw thread's.
bool PlayerMap(MapReadout* out) noexcept;
// A PvP commander (pvp.cpp, the committed match): the M map is their view; it opens by itself and the map key / Esc do
// not shut it while this is on (the stats key still shows its page). Any thread.
void MapSetCommander(bool on) noexcept;
// The same for the commander mode (commander.cpp: on while this mission's commander mode holds for this player, off at the
// mission's reset). A flag of its own: the PvP tick sets its own every frame. Any thread.
void MapSetCommanderMode(bool on) noexcept;
// The map holds the player's input (every key the plugin reads gives way: KeyHeld helpers test this).
bool MapPointerInput(const unsigned char* human,float* dx,float* dy) noexcept;
bool MapHoldsKeys() noexcept;
// Published map/TV input ownership for this exact soldier, including closing-key drain.
bool MapHoldsHumanKeys(const unsigned char* human) noexcept;
// The camera is the map's this frame (open, or easing back): the HUD keeps its last game view for the aim (CameraRay).
bool MapOwnsView() noexcept;
// The camera world matrix (16 floats, as a camera's +0x220 holds it) the game's look-to makes at `eye` looking at `look`
// (game thread; camcorder.cpp's picture-in-picture). False: no direction.
bool MapLookMatrix(const float* eye,const float* look,float* m) noexcept;
// The stock view of the camera following `human` as the last camera step had it (its eye and forward row; game thread,
// the camcorder's free camera starts there). False: no fresh step of that camera.
bool MapStockView(const void* human,float* eye,float* forward) noexcept;
// The view the camera hook shows in place of the stock one this step (the M map, the Tempest's TV, the camcorder's free
// flight, easing in and out): its eye and the point it looks at (local). False: the stock view.
bool MapShownView(float* eye,float* look) noexcept;
// The map holds this camera's stock HUD off in the current mission: only its follower gauge bars give way too.
bool MapHidesStockHud(const void* camera) noexcept;
}  // namespace crew

namespace crew {
// map.cpp: the game window's mouse wheel for the magnified sight's range (`hold` while it is up: the wheel's notches are
// swallowed and counted, up +; the count since the last call), and the first XInput pad's buttons now (false: none).
int TakeScopeWheel(bool hold) noexcept;
bool MapPadButtons(std::uint16_t* buttons) noexcept;
// ...with the left stick past halfway as its D-pad: a menu's buttons.
bool MapPadMenuButtons(std::uint16_t* buttons) noexcept;
// The same pad with its analog triggers (0..255), for the controlled enemy's attack keys.
bool MapPadState(std::uint16_t* buttons,std::uint8_t* leftTrigger,std::uint8_t* rightTrigger) noexcept;
}  // namespace crew
