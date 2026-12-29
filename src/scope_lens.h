// The picture-in-picture scope's lens view (scope_pip.h; docs/re/scope-pip-re.md §4-§5): the engine's own fourth viewport
// (kLensViewport = 3) renders the world again through a TraceCamera that follows the player's camera (the engine's
// stereo_camera debug command makes the same camera), at the lens's narrow field and at the lens's own resolution. The
// lens's pixels are a real render at the scope's power, not a magnification of the frame: their clarity does not drop
// with the power (the maintainer, 2026-11-10, of the magnified centre: "画质不能接受").
//
// Game thread, inside the render recording 0x11978D0 (System::update at 0x1198FA4):
//  - viewport 0's projection (0x1197B50 -> 0x118DFF0): while the scoped soldier's camera (Want) left the frame
//    unmagnified, the lens camera is made viewport 3's current camera for this recording ("armed");
//  - viewport 3's projection: the lens camera takes viewport 0's camera's world matrix, near / far and +0x20 exactly
//    (not the TraceCamera's own 0.2 m eye offset) and the lens's field (scope_pip.h LensViewFov);
//  - viewport 0's tail (post stage and its composite to the screen: 0x1198742 / 0x1198753 / 0x1198777 / 0x119879F /
//    0x11987BF) stays where the engine records it, right after viewport 0's own world, so every renderer state it reads is
//    viewport 0's (as in a split screen, each viewport's world and tail in turn). While armed and the last recording
//    rendered the lens view at this side, one command of the plugin's own goes in right before that tail
//    (InfantryScopeLensCommand: the lens view's world colour from the last recording drawn into viewport 0's): the lens
//    is one frame behind the frame round it. 2026-11-21: the first version held viewport 0's tail until after viewport
//    3's world (to have no frame of lag); in the game its post stage then ran on viewport 3's renderer state and wrote
//    only an S x S square top left (black), the rest of the screen never redrawn: a frozen picture;
//  - viewport 3's tail is never recorded (the lens view never reaches the screen);
//  - the loop's submit (0x119889B -> 0x111B410): viewport 3's current camera taken off again (no HUD stage, no other code
//    ever sees a fourth player's camera).
// Refused (logged once, until the next mission): a local split screen (viewport 1 or 2 has a camera), viewport 3 used by
// something else, the camera never joining the viewport. Then InfantryScope=2 shows mode 1's picture.
// Addresses: RVAs into EDF.dll TimeDateStamp 0x678CCB46, checked byte by byte at install (tests/scope_lens_native_audit.py).
#pragma once

struct ID3D11DeviceContext;

namespace crew {
namespace scopelens {
// At load: every site and callee checked, the recording's calls redirected. False (logged): no lens view.
bool Install() noexcept;
bool Installed() noexcept;
// Game thread, the render recording: `fn` runs at each viewport's projection (0x1197B50), before the lens view's work and
// the native projection (the camera's interpolation, frame_rate_view.cpp). Redirects the call if the lens view has not.
using BeforeProjectFn=void(*)(void* camera,const int* rect);
bool SetBeforeProject(BeforeProjectFn fn) noexcept;
// Game thread (the camera step): `camera` (a CharacterGhostCamera) is the scoped soldier's, its step left the frame
// unmagnified, the scope's vertical FOV `scopeFov`. nullptr: no lens wanted. Stale after kFreshMs.
void Want(const void* camera,float scopeFov) noexcept;
// Whether the lens view is refused this mission (any thread).
bool Refused() noexcept;
// The lens view's side (S x S) the last armed recording used (render thread: the lens view's world end checks it). 0: none.
int Side() noexcept;
// The camcorder's picture-in-picture (camcorder.cpp, game thread, every step it is wanted): viewport 3 renders `world`
// (the camera's 16-float world matrix, as +0x220 holds it) at the vertical field `fov`, into `share` {x, y, w, h} of the
// main view (camcorder_logic.h PipShare), its tail recorded where the engine records it (post stage and composite into
// that rectangle, a split screen's second viewport). The lens comes first: while the scope wants it there is no
// picture-in-picture. Stale after stepfresh::kEveryStep steps; nullptr: none.
void WantPip(const float* world,float fov,const float* share) noexcept;
// Install at load. Called on the render thread after the inset's native composite, before the HUD.
// The swap chain and rectangle are borrowed for this call only.
using PipBeforeHudFn=void(*)(void* chain,ID3D11DeviceContext* ctx,const float* share) noexcept;
void SetPipBeforeHud(PipBeforeHudFn fn) noexcept;
// Whether the last recording rendered the picture-in-picture and it is still requested (any thread).
bool PipShown() noexcept;
// Mission start (game thread): the lens camera (the engine destroyed it with the mission's cameras) let go, a refusal
// forgotten.
void Reset() noexcept;
}  // namespace scopelens

// Render thread, the lens command (recorded by scope_lens.cpp right after viewport 0's world, before its post stage; the
// lens view it draws was rendered by the last recording): infantryscope.cpp composites the lens.
void InfantryScopeLensCommand(ID3D11DeviceContext* context) noexcept;
}  // namespace crew
