// The camcorder (src/camcorder.cpp; docs/manual 摄像机; the user 2026-11-30, camcorder_logic.h): a camera of the player's own,
// flown free (the main view, the soldier held through the map's hold), left fixed or following the player at a fixed
// world offset and orientation (shown in a picture-in-picture: scope_lens.cpp's viewport 3, WantPip), photos and
// recordings of the screen or the picture-in-picture (camcorder_capture.h). Local only: no message goes online; the
// player's own soldier keeps being replicated as the game does (held in free mode, it simply stands).
// Game thread: CamcorderFrame from the player's soldier pre-update (map.cpp MapHumanFrame), CamcorderView from the
// camera step (map.cpp Camera).
#pragma once
#include "camcorder_logic.h"

namespace crew {
// The player's input map.cpp reads for it (it owns the soldier's pad record).
struct CamInput {
    bool front;        // the game's window in front (keys and mouse count)
    float dx,dy;       // the game's own mouse delta this frame (mouse units; 0 with none)
};
// The player `human`'s frame (game thread, the soldier pre-update, after the TV's). `mapOpen`: the map holds the keys
// (the camcorder's keys wait). True while the camera holds the soldier (free mode).
bool CamcorderFrame(unsigned char* human,bool mapOpen,const CamInput& in) noexcept;
// The free camera's view (any thread): the soldier it is for, the eye and a point ahead; false: not flying free.
bool CamcorderView(const void** human,float* eye,float* look) noexcept;
// A probe's fixed view (game thread; tests: src/streamworld_objects.cpp's shots): the main view from `eye` toward
// `look`, the soldier held, the keys and pads left alone, whatever the ini's Camera says, until CamcorderScriptOff (or
// the next mission). False: no direction (eye == look).
bool CamcorderScript(const float* eye,const float* look) noexcept;
void CamcorderScriptOff() noexcept;
// Whether the camera holds the plugin's keys (MapHoldsKeys), and this soldier's (MapHoldsHumanKeys).
bool CamcorderHoldsKeys() noexcept;
bool CamcorderHoldsHumanKeys(const unsigned char* human) noexcept;

// The HUD's line (hud.cpp): the mode, the picture-in-picture, a recording's time, the last saved file's result.
struct CamcorderReadout {
    camcorder::Mode mode;
    bool pip;              // shown (scope_lens.cpp rendered it last frame)
    bool recording;
    float seconds;         // the recording's length so far
    int saved;             // a moment after a capture: 1 a photo saved, 2 a recording saved, -1 a failure; else 0
};
bool PlayerCamcorder(CamcorderReadout* out) noexcept;

// At load: the capture's Present hook (camcorder_capture.cpp). False (logged): no photo / recording.
bool InstallCamcorder() noexcept;
// Mission start (game thread): off, a recording finished.
void ResetCamcorder() noexcept;
}  // namespace crew
