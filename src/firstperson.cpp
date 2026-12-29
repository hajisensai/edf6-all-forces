// First person on foot (docs/manual 第一人称; plan: the user, 2026-10-12). RE: docs/re/fp-render-re.md (the draw, its passes,
// the draw pose), docs/re/fp-soldier-re.md (the aim frame, the aim the network carries). Two hooks, both this machine's
// picture only (nothing here changes what the body does, where shots start or what the network sends):
//  - The camera (H layout, camera-re.md §3): CharacterGhostCamera's per-frame slot 4 (0xF86A0) is chained; after it the
//    eye row (+0x250) is moved to the local player's head, the rotation left as the stock step built it (the soldier's
//    aim frame +0x60, whose pitch and yaw the third-person camera turns with). The eye is the head bone's place in the
//    yaw-only body frame (+0x5E0), eased, so the animation's bob does not shake the view. The stock matrix is put back
//    before the next step (its easing reads it), as map.cpp does. The map and the TV chain outside this hook: their
//    views win while they are open and they ease from this one.
//  - The draw (H, fp-render-re.md §1-2, §17): AnimationModel's draw (vtable slot 1, 0x6BF9F0) runs on a render thread
//    (measured: not the camera step's, and up to three update steps after it: T is composed there, DrawTransforms) and
//    builds the skinning palette from the draw pose array ([inst+0x30], one 4x4 a bone) inside the call. For the local
//    player's body and weapons, in the colour passes (1 G-buffer, 2 translucent, 5 the far camera) that array is
//    rewritten for the call and put back after: every pose P becomes P·T (fp_view.h: the viewmodel in front of the
//    camera). The body colour draw submits only triangles weighted to one visible arm (fp_skin.h / fp_skin_gpu.cpp);
//    torso and mixed shoulder triangles are excluded, not collapsed. The shadow pass (3) stays native and the
//    occluder depth pass (0) skips the viewmodel. The
//    bones' world matrices (+0xB0), which the muzzles, the shots and the network read, are never touched.
//  - The muzzle flash (H, fp-render-re.md §5): a shot of the player's weapon (0x696FD0) hands its flash the muzzle's shot
//    matrix through weapon+0x4C0 (the flash keeps that pointer and copies the matrix each of its 3 updates); the call to
//    the effect factory there (0x697FD0) is redirected so that, for the player's weapons in first person, the pointer
//    becomes an owned matrix after native construction: the shot's immutable muzzle-to-weapon offset through the
//    current weapon pose and T. Both primary and Umbra deleting destructors retire its borrowed matrix; a camera
//    reset freezes it until then. The round itself was made before that call from the real muzzle. Its size and
//    brightness are its constructor's reading of the weapon's MuzzleFlash_CustomParameter (fp_flash.h): for a flash this
//    view takes over, those elements are scaled for that one construction and put back (FirstPersonFlashScale, relative
//    to the gun as drawn, and FirstPersonFlashBright); every other flash, the third person's and other players', is native.
//  - The shot's kick (fp_view.h ShotAnchor): every weapon class fires through 0x696FD0, whose head hook is heli.cpp's
//    (shared with the medic work, installed here by InstallShotEntry on its own prologue check, not the heli profile);
//    it tells FirstPersonShot after each round. Around a shot each hand's anchor is the weapon root's
//    rest before it, so the stock firing animation of the arms (which carries the weapon root) shows in first person.
//  - The aim line (H call, M meaning): a soldier's weapon with a trajectory line (the grenade launchers' red arc) builds
//    it with 0x6899F0(line, &start, &velocity, &gravity) from its muzzle (the call at 0x6888D9); the call is redirected and,
//    for a line that starts at the player in first person, its start is moved through T (the viewmodel's muzzle); the
//    arc keeps its own velocity and gravity. Only the picture moves: the round flies from the real muzzle as before.
//  - The laser sight (H slot 2 / call, fp-render-re.md §5): its beam is drawn from the viewmodel's muzzle along the
//    viewmodel's bore, and its dot is cast (0x11A70B0 at 0x68934C) along that same bore: gun, beam and dot one pose, the
//    viewmodel's recoil included (LaserCastHook). Only the laser's picture: shots, muzzle entries and the network are native.
//  - The culling (H setter, measured): Umbra culls a model by its bounds box (model+0x110, handed over by 0x11B30C0).
//    The real weapon and arms go below the view in a reload's third-person animation and were culled with the viewmodel
//    in front of the camera (the whole player, shadow too, for half a second). The real box through T was not enough
//    (the Wing Diver's weapon, that near the eye, was still drawn in one frame in seven): in first person each camera
//    step hands Umbra a box around the eye for the body and the weapons in hand (the camera inside it: never culled),
//    and the real boxes back on the way out. That is done at the render recording's first projection (render_record.cpp,
//    FirstProjection): the recording's own loop first (0x1197950: slot 3 -> 0x6C06A0 -> 0x11B30C0(model,model+0x110))
//    puts every soldier's real box back, the body's and the weapons' in hand, on every frame (M001, 2026-11-24: 18000 of
//    18000 frames, while the boxes were placed before the recording). Before that move the placement never reached a
//    draw, which is why the Wing Diver's gun with the camera in the head was still left out of the visible set four
//    frames in five (drawn every frame in the third person, measured; "the same with the placement off"). So the main
//    view's opaque pass is completed as well: after its list (0x11E1630 for each object,
//    pass 1) and before the pass ends (0x11E1590(system, 1), its call at 0x11E2572 redirected), a model of the
//    viewmodel the pass has not drawn this frame is submitted the same way.
//  - Two hands (measured: the Fencer's weapons hung below the view): each weapon in hand (each weapon set's current one)
//    belongs to the hand its mount bone is on (weapon+0xE88, the record of `arms_r` / `arms_l` / `armsFlip_l`...: the
//    name's _l), and each hand has its own T anchored on its own weapon, the left grip the right one mirrored. A hand
//    with none shares the other's (the Ranger's left hand on the rifle's guard); with none in either, the aim frame.
//    The body's bones whose name ends in _l take the left T, the others the right. Weapons not in hand (on the back,
//    put away) are not drawn in the colour passes (their shadow is).
//  - The batches (H, measured: the Wing Diver's gun was drawn one frame in four): the draw submit 0x11E1630 hands an
//    object whose +0x18 holds a batch to that batch (it draws its members itself, not through their slot 1); only one
//    without a batch is drawn by its own draw. In first person each weapon in hand is taken out of its batch (+0x18
//    cleared, the batch kept) so its draw comes here; the batch goes back when the weapon leaves the hand or the view
//    leaves first person, if the weapon is still one of the player's (never into a weapon already gone).
//  - The camera's first row points to the screen's left (measured: a grip at +x drew on the left), so every "right" the
//    ini and the motion speak of is mirrored into it here (x, yaw and roll negated).
// All addresses are RVAs into EDF.dll TimeDateStamp 0x678CCB46.
#include "render_coverage.h"
#include "boarding_rig.h"
#include "frame_rate_view.h"
#include "soldier_factory.h"
#include "render_record.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "plugin_log.h"
#include "scene.h"
#include "highcam.h"
#include "sazabi.h"
#include "seats.h"
#include "sightzoom_api.h"
#include "turretcam_api.h"
#include "view.h"
#include "vhud.h"
#include "render_snapshot.h"
#include "firstperson.h"
#include "continuous_laser.h"
#include "render_offset.h"
#include "edf/weapon.h"
#include "fp_view.h"
#include "vehicle_look.h"
#include "fp_motion.h"
#include "ride_motion.h"
#include "fp_flash.h"
#include "fp_aim.h"
#include "heli.h"
#include "log_once.h"
#include "fp_skin_gpu.h"
#include "infantryscope.h"
#include "thermal.h"
#include "gpufx/gpufx.h"
#include "gpufx/gpufx_mesh12_game.h"
#include "enemy_control.h"
#include "map.h"
#include "memory.h"
#include "origin_shift.h"
#include "edf/host.h"
#include <d3d11.h>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <cwchar>

namespace crew {
namespace {
using fpview::M4;

// The camera (map.cpp's layout): its per-frame slot, target soldier, world matrix rows, near clip.
constexpr unsigned kCamVtable=0x1768C10,kCamStep=0xF86A0;
constexpr std::size_t kCamStepSlot=4,kCamTargetRef=0x350,kCamTarget=0x360,kCamMatrix=0x220,kCamEyeRow=0x250,kCamNear=0x28;
const unsigned char kCamStepCode[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x56,0x41,0x57,0x48,0x81,0xEC,0x90};
// AnimationModel's draw (slot 1): draw(model, ctx, pass, view). Its LODs: the base one embedded at +0x160, the others
// an array at [+0x250] (count +0x260, 0xF0 each); a LOD's skeleton instance at its +0x58.
constexpr unsigned kModelVtable=0x17C4030,kModelDraw=0x6BF9F0;
constexpr unsigned kMeshCall=0x1103FD1,kMeshDraw=0x10FF4E0;
constexpr unsigned kMeshPrepare=0x10FFAC0,kMeshPass=0x1151330,kFlushDrawState=0x11597E0;
constexpr unsigned kLaserDrawVtable=0x17E2480,kLaserDraw=0x6882A0;
const unsigned char kMeshDrawCode[]={0x40,0x53,0x55,0x41,0x56,0x48,0x83,0xEC,0x40};
const unsigned char kLaserDrawCode[]={0x4C,0x8B,0xDC,0x55,0x53,0x56,0x57};
constexpr std::size_t kModelDrawSlot=1,kBaseLod=0x160,kLods=0x250,kLodCount=0x260,kLodStride=0xF0,kLodInst=0x58;
const unsigned char kModelDrawCode[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,
                                      0x4C,0x8B,0x91,0x50,0x02,0x00,0x00,0x48,0x8D,0xB9,0x60,0x01,0x00,0x00};
// A skeleton instance: bone records [+0x10] (0x110 each: +0 the name, +0xB0 the world matrix), count +0x20, the draw
// pose array [+0x30] (0x40 a bone).
constexpr std::size_t kInstBones=0x10,kInstCount=0x20,kInstPose=0x30,kBoneStride=0x110,kBoneWorld=0xB0;
constexpr int kMostBones=256,kMostInsts=4;
// The soldier: its aim frame +0x60 (pitch and yaw), yaw-only body frame +0x5E0, body model +0x860 and its skeleton
// +0x900, ragdoll +0x1180, a class gadget's own view +0x224 (the Air Raider's strike view: the stock camera stays), the
// look smoothing +0x1260 (0.3 a frame; fp-soldier-re.md §5), weapons [+0x1950] (count +0x1960) each with its model at
// +0xF30.
constexpr std::size_t kAim=0x60,kBodyFrame=0x5E0,kBodyModel=0x860,kBodyInst=0x900,kRagdoll=0x1180,kSpecialView=0x224,
                      kLookSmooth=0x1260,kHumanVehicle=0x1548,kWeapons=0x1950,kWeaponCount=0x1960,kWeaponModel=0xF30;
constexpr unsigned kSoldierVts[]={0x17CDF28,0x17D0FF8,0x17CF5B8,0x17CF100};   // Ranger, Wing Diver, Fencer, Air Raider
constexpr int kMostWeapons=16;
// The motion's cues (fp-soldier-re.md §3-4): the smoothed look (pitch, negative up; yaw) +0x1240/+0x1244, the position
// +0x90, the character proxy's support +0x711 (2 = on the ground), frames on the ground +0x1264 (0 -> 1 = a landing), the
// action limits +0x5D0 (each stock move writes its own value on entry); the hands' weapon sets [+0x1970] (count +0x1980,
// 0x150 each, the weapon in hand **(set+0x40)). A weapon: shots fired +0xBD0, its fire state +0xBD4 (3 = a reload's
// animation runs, 4 = its _finish: 0x693DB5 / 0x693D0E), the reload's frames left +0xE68 (both states run while it is
// above 0: 0x693BAF; payload.cpp's reload bar reads it too), ReloadTime +0x20C (frames), FireRecoil +0x37C.
constexpr std::size_t kLook=0x1240,kPos=0x90,kSupport=0x711,kGroundFrames=0x1264,kActLimit=0x5D0,
                      kSets=0x1970,kSetCount=0x1980,kSetStride=0x150,kSetWeapon=0x40,kTrigger=0xD70,
                      kShotCount=0xBD0,kFireState=0xBD4,kReloadTime=0x20C,kFireRecoil=0x37C,
                      kReloadLeft=0xE68;
constexpr int kMostSets=4,kMostReloadFrames=900;
// A weapon the third person shows (H, docs/re/fp-soldier-re.md §8): 0x696150(weapon, shown) writes +0x78C and shows / hides its
// model in Umbra (0x6C04B0 -> 0x11B3480). 1 = shown: the weapon switch hides every weapon with 0 and shows the chosen one
// with 1 (0x590C2D / 0x590CEF), the ride's entry hides with 0 and its exit shows with 1 (0x5A16E4 / 0x5A18B4), an appeal
// (0x59A880) hides each set's weapon only for its argument "0". A weapon at 0 is not in hand here.
constexpr std::size_t kWeaponShown=0x78C;
// A muzzle entry's shot matrix (H, fp-soldier-re.md §2.1-2.2): rows right / up / forward at +0x50 / +0x60 / +0x70 (read
// by 0x691560 for each round: 0x69168B), the position at +0x80 (0x6972C5, pulled back out of a wall by 0x696FD0).
constexpr std::size_t kShotRows=0x50;
// The stock moves by the value they write to +0x5D0 (§3.3; H for the Ranger's sprint and the rolls, L for the Fencer's
// and the Wing Diver's: Debug=1 logs every change to match them). Only the Ranger's is a sprint (a run held); the
// Fencer's (0xA38 its dash, measured 2026-10-14: 0.2 s a press, toggling at each one) and the Wing Diver's are bursts
// of thrust: a dash (fp_motion.h).
constexpr std::uint32_t kSprints[]={0x29E},kDashes[]={0x29,0x3D,0xA38,0x25,0xE39},kRolls[]={0xE3C};
// The muzzle flash: the shot's call of the effect factory (rcx the factory, rdx, r8 the flash class [weapon+0x480], r9
// &weapon+0x488: the flash takes its matrix pointer from weapon+0x4C0 = r9+0x38).
constexpr unsigned kFlashCall=0x697FD0,kEffectCreate=0x1194280;
constexpr std::size_t kFlashParam=0x488,kFlashMatrix=0x4C0;
constexpr int kFlashSlots=64;   // never reused until the native effect is destroyed
// The aim line's build (a soldier weapon's call of it) and how near the player's chest its start must be to be theirs.
constexpr unsigned kAimLineCall=0x6888D9,kAimLineBuild=0x6899F0;
// Umbra's object transform setter (0x6C06A0 calls it with model+0x110 after an update).
constexpr unsigned kUmbraPlace=0x11B30C0;
constexpr std::size_t kModelBounds=0x110,kUmbraObject=0x10;
constexpr float kEyeBox=2.0f;
// Native camera update submits its camera-to-world to Umbra before our camera callback returns. Capture that exact
// frame at the verified main-camera call site, rather than comparing the later, differently timed camera matrix.
constexpr unsigned kCameraSubmitCall=0x118E10A,kCameraSubmit=0x11D46D0;
// The main view's opaque pass: each object submitted by 0x11E1630(system, object, 1); the pass ended by
// 0x11E1590(system, 1), called at 0x11E2572.
constexpr unsigned kSubmit=0x11E1630,kPassEnd=0x11E1590,kPassEndCall=0x11E2572;
using SubmitFn=void(__fastcall*)(void*,void*,int);
using PassEndFn=void(__fastcall*)(void*,int);
ULONGLONG renderFrame=0;               // the renders started
struct Drawn1 { const void* model; ULONGLONG frame; };
constexpr std::size_t kBatch=0x18;   // a drawn object's batch (0x11E1630)
constexpr int kMostUnbatched=8;   // m each way from the eye: the box Umbra gets for the viewmodel's models
const unsigned char kUmbraPlaceCode[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x55,0x48,0x8D,0x68,0xA1,0x48,0x81,0xEC,0x90};
using PlaceFn=void(__fastcall*)(void*,const float*);
bool placeOk=false;
constexpr float kAimLineReach=2.0f,kChestUp=1.2f;
// Without a weapon to anchor on (the Fencer's two hands, empty hands) the viewmodel turns about a point near where the
// hands are (the eye's frame: right, up, ahead, m); with one, about its grip.
const float kPivot[3]={-0.2f,-0.3f,0.4f};   // in the camera's frame: x to the left
constexpr std::size_t kWeaponMount=0xE88;   // the record of the owner's bone the weapon hangs on (0x68AEE9)
constexpr int kRight=0,kLeft=1;
constexpr float kGadgetFar=10.0f,kGadgetHigh=3.7f;   // m from the feet: the stock eye of a gadget's view (VR mod: >10 m, >2 m over the head)
// Deforming upper arms (including twists), forearms, palms and fingers. The clavicle and weapon mount are not
// deformable limb sections: their torso-side cloth faces would otherwise move with an unrelated segment. The
// colour topology mask excludes those and mixed torso seams while retaining the upper arms, rather than cutting
// the sleeve at the elbow. FitArm solves a connected two-bone chain whose open shoulder end stays outside the view.
const wchar_t* const kArmBones[]={L"jowan",L"kawan",L"te_",L"fing",L"ring",L"little",L"index",L"middle",
                                  L"thumb"};

using CamStepFn=void(__fastcall*)(void*,void*);
using DrawFn=void(__fastcall*)(void*,void*,int,void*);
CamStepFn nextCamStep=nullptr;
bool camOk=false,drawOk=false;
bool shotSendOk=false;   // InstallShotSend: a round is turned only when its send sends the turned rows (heli.h)
// The module that holds the model draw when another plugin replaced it outright (not a chain onto the stock draw
// our hook could sit on): EDF6RangerFPS swaps the slot and recolours the same skin palette, so the two first
// persons cannot both draw. Named in the install line and once when the key is pressed (empty: not the reason).
char drawOwner[64]{};
bool drawOwnerToldOnKey=false;

// The draw hook is on every vtable whose slot 1 is the stock draw (a model class that keeps it): each its own next.
struct Hooked { const void* vtable; DrawFn next; };
Hooked hooked[8]{};
int hookedCount=0;
void __fastcall DrawHook(void* model,void* ctx,int pass,void* view);
bool HookDrawOf(void** vt) noexcept;
int HandOfModel(const void* model) noexcept;
const unsigned char* HandWeapon(int hand,bool* flip) noexcept;
bool HandBounds(int hand,const unsigned char* w,M4* out) noexcept;
int BoneIndex(const unsigned char* inst,const wchar_t* name) noexcept;

struct Unbatched { const void* model; void* batch; const void* ctrl; };
struct alignas(16) Flash { float m[16]; M4 local; const void* model; void* effect; int hand; unsigned reserved[3]; };
struct CameraApplied { void* cam=nullptr;fpview::CameraWrite edit{}; };
struct KeyGesture {
    const unsigned char* human=nullptr;
    const void* control=nullptr;
    std::uint64_t press=0;
    bool was=false,rode=false,cancelled=false;
};
// --- What the camera step leaves for the draws (State: game thread only; the draws read only DrawSnap) ---
// What the draws read of a camera's state (docs/re/fp-render-re.md §17.5): the draws run on a render thread while the
// game thread's camera step rewrites State, so the step publishes this as a whole (Publish, a sequence count: odd
// while it is written) and each draw takes its own consistent copy (TakeSnapshot) instead of reading State fields
// as they change under it. What a draw itself writes is DrawOwn's, never State's.
struct DrawSnap {
    bool on,riding;
    const void* body;
    const void* bodyCtrl;const void* rideCtrl;
    const void* rideModel;      // riding: the vehicle's model (its instruments)
    const void* weapons[kMostWeapons];
    const void* weaponCtrls[kMostWeapons];
    int weaponCount;
    const void* inHand[kMostSets];
    const void* inHandCtrls[kMostSets];
    int handOf[kMostSets];
    int inHandCount;
    bool viewOk[2],shown[2],onOther[2],placeWeaponOk[2],placeBodyOk[2],shoulderOk[2],boundsOk[2];
    M4 view[2],otherBox[2],placeWeapon[2],placeBody[2],bounds[2];
    wchar_t bodyMount[2][24];
    float shoulder[2][3];       // each arm's shoulder in the camera's own frame (x left, y up, z ahead), shrunk by s
    int reloadLeft;
    bool hasCam;                // a camera is bound to this state (the single-view route without native parameters)
    M4 camera;                  // the camera matrix the step left (a draw without its own native view)
    int rideSeat;               // riding: the seat, its instruments' readings (FirstPersonInstrumentReadings)
    M4 seatInView;bool seatInViewOk;  // rigid cockpit placement relative to this seat's final camera
    bool instrumentsReady;
    instruments::Readings instruments;
    bool panoramic;             // riding a panoramic seat (RideView::panoramic): the vehicle's own bones folded in its draw
    float boot;                 // ...seconds into its boot (cockpit_instruments.h BootShown; past kBootEnd: no boot)
    float stick[4];             // riding: the seat's sticks as its control sticks lean (State::stick)
    M4 probeAnchor[2];bool probeAnchored[2];   // Debug=1: each hand's anchor as the camera step read it
    bool nativeArms;            // a stock action (fp_aim.h NativeArms): the arms as its animation poses them, no IK
};

struct State {
    Unbatched unbatched[kMostUnbatched]{};
    Flash flashes[kFlashSlots]{};
    int flashNext=0;
    CameraApplied cameraApplied{};
    KeyGesture key{};
    const unsigned char* nativeWeapon[2]{};
    float nativeRest[2][3]{};
    bool on;                    // the local player's underlying camera is in first person
    bool overridden;            // an outer camera owner (map/TV, including its transition) draws this viewport
    unsigned char* human;       // that player
    unsigned char* cam;         // its camera
    const void* body;           // its body model
    const void* bodyCtrl;const void* rideCtrl;
    const void* weapons[kMostWeapons];
    const void* weaponCtrls[kMostWeapons];
    int weaponCount;
    const void* inHand[kMostSets];   // the weapons in hand (each set's current one): their models
    const void* inHandCtrls[kMostSets];
    int handOf[kMostSets];           // ...and the hand each is in (kRight, kLeft)
    int inHandCount;
    float eyeLocal[3];          // the eased eye in the body frame
    bool fresh;                 // the eye taken as it is next frame
    float savedSmooth,stepNear,writtenNear;
    bool nearSet,smoothSet,stepNearSet;   // nearSet: writtenNear is this state's claim on the camera's near plane
    // The motion: last frame's readings and the springs.
    bool have;
    float pitch,yaw,pos[3],vy;
    std::int32_t groundFrames;
    std::uint32_t act;
    const unsigned char* held[kMostSets];
    std::int32_t shots[kMostSets],fire[kMostSets];
    int reloadLeft;
    fpmotion::State motion;
    struct ShotEvent { const unsigned char* weapon; int count; float recoil; } shotEvent[2];
    // The kick (fp_view.h ShotAnchor): each hand's hold, the weapon it is for, the rounds FirstPersonShot told since the
    // last camera step, and the weapon's own shot count then (a second witness: +0xBD0 rises with each local round).
    fpview::ShotHold shotHold[2];
    const unsigned char* shotWeapon[2];
    int shotsTold[2];
    std::int32_t shotCount[2];
    int sampledShots,notifiedShots;
    M4 moved[2];                // the motion as a matrix about each hand's grip (fp_view.h MotionMatrix)
    bool viewOk[2];             // each hand's T this frame (kRight, kLeft), built by the camera step
    M4 view[2];
    float grip[2][3],hold[3];    // the hold the camera step chose for each hand (camera frame, x left), the aim frame's
    // Each hand's anchor placed in the camera's own frame by the camera step: its weapon's root, and the body's bone
    // that root hangs on (bodyMount). The draw composes its T from these, the poses it draws and its own camera
    // (DrawTransforms): the draws run on another thread, up to three update steps after the camera step (§17).
    M4 placeWeapon[2],placeBody[2];
    bool placeWeaponOk[2],placeBodyOk[2];
    wchar_t bodyMount[2][24];
    float shoulder[2][3];bool shoulderOk[2];   // each arm's own shoulder in the camera's frame, shrunk (Placements)
    bool shown[2];              // visible arm ownership for the colour topology mask (neither while riding)
    bool axisOk[2];             // a point on the axis of the weapon each hand holds, after T (the weapon's root)
    float axis[2][3];
    bool onOther[2];            // a free hand drawn on the other hand's weapon, whose bounds after T are otherBox
    M4 otherBox[2];
    // Each hand's weapon's size along its own axes (WeaponBounds), taken once a weapon: the hold it is fitted to is the
    // weapon's, not the frame's (a reload's magazine bone does not move the gun).
    // Debug=1: the steadiness probe (Probe), the camera step's half (the draws' half is DrawOwn's).
    bool probeHave[2],builtReady;
    float probeRoot[2][3],probeStep[2],probeSubmitOff;
    unsigned probeSubmits,probeSubmitsOff,probeFrames,probeAir;
    float probeSpeed,probeMountGap[2],probeMountLeast[2];
    bool probeMountHave[2];
    M4 built;                   // the camera matrix the viewmodel was built on this step
    M4 probeAnchor[2];bool probeAnchored[2];
    unsigned probeCamThread,probeCamSteps;
    const unsigned char* boundsOf[2];
    bool boundsOk[2];
    M4 bounds[2];
    bool riding;                // in a vehicle: the eye at the seat's cockpit, the rider not drawn (Ride)
    RideView ride;
    ride_motion::Suspension seatMotion;
    CockpitScreens screens;     // ...and its screens round the eye (VehicleScreens), for the HUD
    instruments::Readings instruments;
    bool instrumentsReady;
    ULONGLONG bootAt;           // a panoramic seat's boot began (GameMs; 0: this ride does not boot)
    float stick[4];             // the seat's left x, y and right x, y sticks, followed (cockpit_instruments.h StickFollow)
    ULONGLONG stickAt;          // ...as of this GameMs (0: not yet this ride)
    bool gunCamera;             // the seat's view is its gun camera's (Ride: fp_view.h GunCameraFrame), last said in the log
    bool nativeArms;            // every weapon in hand hidden by the third person (an appeal): the arms native (fp_aim.h)
    // The aim (fp_aim.h Converge): on foot this camera step (aimOk) and the view's direction it left (aimCamDir); the
    // map's hit along the last line asked (aimHitEye / aimHitDir, aimHit m, < 0 none): one ray for a burst's rounds.
    bool aimOk,aimHitHave;
    float aimCamDir[3],aimHitEye[3],aimHitDir[3],aimHit;
};
/// Each local camera owns its pose, motion, batches and effects. Never evict another local player's view.
constexpr int kLocalViews=4;
State states[kLocalViews]{};
// Each local camera's player as its last step saw it (game thread): this machine's players, split screen's two.
struct LocalSeen { unsigned char* human; ULONGLONG at; };
LocalSeen localSeen[kLocalViews]{};
constexpr ULONGLONG kLocalSeenMs=1000;
// Draws may lag the camera step by several submits. Publish values for the render thread
// to read independently of the camera's live State, and retain its eight most recent views.
constexpr int kViewHistory=8;
struct ViewHistory { M4 view[kViewHistory]; bool ok[kViewHistory]; bool sent[kViewHistory]; const void* who[kViewHistory]; int next; };
struct Published {
    RenderSnapshot<DrawSnap> snap;
    RenderSnapshot<ViewHistory> views;
};
Published published[kLocalViews]{};
thread_local const DrawSnap* drawSnap=nullptr;   // the draw in progress's copy (render thread)
const DrawSnap& Snap() noexcept { static const DrawSnap none{};return drawSnap ? *drawSnap : none; }
struct SnapScope {
    const DrawSnap* before;
    explicit SnapScope(const DrawSnap* next) noexcept : before(drawSnap) { drawSnap=next; }
    ~SnapScope() { drawSnap=before; }
};
// Only inspect the current native model's embedded owner field; never dereference a cached control block.
// A pooled model address is not its identity. An old snapshot must not pose a new NPC/weapon at that address.
bool ModelOwnerIs(const void* model,std::size_t ownerOffset,const void* control) noexcept {
    if(!model || !control)return false;
    const auto owner=static_cast<const unsigned char*>(model)-ownerOffset;
    return Readable(owner,kSelfCtrl+8) && !(owner[0x18]&4) && At<const void*>(owner,kSelfCtrl)==control;
}
int SnapHand(const DrawSnap& d,const void* model) noexcept {
    for(int i=0;i<d.inHandCount && i<kMostSets;++i)if(d.inHand[i]==model && ModelOwnerIs(model,kWeaponModel,d.inHandCtrls[i]))return d.handOf[i];
    return -1;
}
void Publish() noexcept;
void ResetToggleGestures() noexcept;
// Keep one committed copy per reader and revision. Nested draws can hold the
// outer draw's copy even after a new camera step publishes.
struct SnapCache { std::uint64_t revision; int users; DrawSnap snap; };
thread_local SnapCache snapCache[kLocalViews]{};
const DrawSnap* SnapshotOf(int index,DrawSnap* scratch) noexcept {
    Published& p=published[index];
    SnapCache& c=snapCache[index];
    if(c.revision && c.revision==p.snap.Revision())return &c.snap;
    DrawSnap* const out=c.users ? scratch : &c.snap;
    std::uint64_t revision=0;
    if(!p.snap.TryRead(*out,revision))return c.revision ? &c.snap : nullptr;
    if(out==&c.snap)c.revision=revision;
    return out;
}
bool TakeSnapshotOf(int index,DrawSnap* out) noexcept {
    const DrawSnap* const snap=SnapshotOf(index,out);
    if(!snap)return false;
    if(snap!=out)*out=*snap;
    return true;
}
bool TakeViews(int index,ViewHistory* out) noexcept {
    struct ViewCache { ViewHistory views; std::uint64_t revision; };
    thread_local ViewCache cache[kLocalViews]{};
    auto& view=cache[index];
    published[index].views.TryRead(view.views,view.revision);
    if(!view.revision)return false;
    *out=view.views;
    return true;
}
// Each thread its own selection: the camera step (game thread) and the draws (render thread) select states at once.
thread_local State* selected=&states[0];
State& Current() noexcept { return *selected; }
// This draw's copy of the selected state's published one (render thread). False: none yet.
bool TakeSnapshot(DrawSnap* out) noexcept { return TakeSnapshotOf(static_cast<int>(selected-states),out); }
// The selected state's published snapshot as the draw in progress (Snap) until the scope ends, without a copy of its
// own while the thread's cached one is current (SnapshotOf); the cached one is held against a nested draw's refresh.
// False: none yet (Snap unchanged).
class DrawSnapScope {
public:
    DrawSnapScope() noexcept : index(static_cast<int>(selected-states)),snap(nullptr),before(drawSnap) {
        snap=SnapshotOf(index,&scratch);
        if(!snap)return;
        if(snap==&snapCache[index].snap)++snapCache[index].users;
        drawSnap=snap;
    }
    ~DrawSnapScope() {
        if(!snap)return;
        drawSnap=before;
        if(snap==&snapCache[index].snap)--snapCache[index].users;
    }
    DrawSnapScope(const DrawSnapScope&)=delete;
    DrawSnapScope& operator=(const DrawSnapScope&)=delete;
    explicit operator bool() const noexcept { return snap!=nullptr; }
private:
    DrawSnap scratch;
    int index;
    const DrawSnap* snap;
    const DrawSnap* before;
};
struct StateScope {
    State* before;
    explicit StateScope(State* next) noexcept : before(selected) { selected=next; }
    ~StateScope() { selected=before; }
};
State* CameraState(const void* camera) noexcept {
    for(auto& state:states)if(state.cam==camera)return &state;
    return nullptr;
}
State* AcquireCamera(void* camera) noexcept {
    if(auto found=CameraState(camera))return found;
    for(auto& state:states)if(!state.cam){state.cam=static_cast<unsigned char*>(camera);return &state;}
    return nullptr;
}
// A state's submitted views retired (game thread): it left first person, or the mission's cameras are gone.
void ClearViews(int index) noexcept {
    Published& p=published[index];
    p.views.Publish([](ViewHistory& v){v=ViewHistory{};});
}
// Mission reset is published from preload; only the game/render thread drops its camera objects and GPU cache.
std::atomic<unsigned> session{0};
unsigned appliedSession=0;
void SyncSession() noexcept {
    const unsigned next=session.load(std::memory_order_acquire);
    if(next==appliedSession)return;
    ResetToggleGestures();
    for(auto& state:states){
        Flash flashes[kFlashSlots];std::memcpy(flashes,state.flashes,sizeof(flashes));
        for(auto& f:flashes)f.model=nullptr;
        state=State{};std::memcpy(state.flashes,flashes,sizeof(flashes));
        selected=&state;Publish();ClearViews(static_cast<int>(&state-states));
    }
    for(auto& seen:localSeen)seen=LocalSeen{};
    selected=&states[0];fpskin::Clear();appliedSession=next;
}
// --- What the draws keep for themselves (render thread only: the game thread never writes or resets it) ---
// The opaque pass's record and the draws' half of the Debug=1 probe. A State is reset whole by the game thread
// (SyncSession, Leave, a caught fault) while a draw may be writing: what a draw writes lives here instead, per state.
struct DrawOwn {
    bool live;unsigned session;
    Drawn1 drawn1[kMostSets+1];   // the viewmodel's models drawn in the opaque pass since its last end
    ULONGLONG pass1;              // that pass's count (PassEndSelected ends it)
    bool wristHave[2];
    float wrist[2][3],wristStep[2],bend[2],drawRoot,drawMount;
    unsigned support[2],supportFallback[2],draws,drawThread;
    ULONGLONG loggedAt;
};
DrawOwn drawOwn[kLocalViews]{};
DrawOwn& Own() noexcept {
    DrawOwn& o=drawOwn[selected-states];
    const unsigned now=session.load(std::memory_order_acquire);
    if(!o.live || o.session!=now){o=DrawOwn{};o.live=true;o.session=now;o.pass1=1;}   // a new mission: nothing carried
    return o;
}
unsigned char* CameraPlayer(const unsigned char* cam) noexcept;
void CaptureRenderCamera(void* camera,const float* world) noexcept {
    State* state=CameraState(camera);
    if(!state)return;
    M4 frame;std::memcpy(frame.m,world,64);
    M4 native;
    const bool sent=fpview::NativeView(frame,&native);
    const bool ok=sent && state->on && !state->overridden;
    const void* const who=CameraPlayer(static_cast<const unsigned char*>(camera));
    Published& p=published[state-states];
    p.views.Publish([&](ViewHistory& v){
        const int at=v.next>=0 && v.next<kViewHistory ? v.next : 0;
        v.view[at]=native;v.ok[at]=ok;v.sent[at]=sent && who;v.who[at]=who;v.next=(at+1)%kViewHistory;
    });
    if(Cfg().debug && state->on && state->builtReady && !state->riding) {
        float off=0.0f;for(int i=0;i<16;++i)off+=std::fabs(frame.m[i]-state->built.m[i]);
        ++state->probeSubmits;
        if(off>1e-3f){++state->probeSubmitsOff;state->probeSubmitOff=std::fmax(state->probeSubmitOff,off);}
    }
}
using CameraSubmitFn=void(__fastcall*)(void*,const float*);
void __fastcall CameraSubmitHook(void* wrapper,const float* world) {
    __try { CaptureRenderCamera(static_cast<unsigned char*>(wrapper)-0x70,world); }
    __except(EXCEPTION_EXECUTE_HANDLER){}
    reinterpret_cast<CameraSubmitFn>(image+kCameraSubmit)(wrapper,world);
}
// Native main-view matrix = inverse(camera + 0x220) with its X/Z columns negated (the render convention).
// +0x60 is the projection, not a second camera. Cache by matrix value as the same parameter block is reused for
// shadow cascades and both local viewports; its pointer and the last camera update cannot identify its owner.
// A draw's view is matched against each camera's recent submits (ViewHistory), the frame that draw renders among them,
// at the same tolerance. `live`: some camera has a first-person view among its submits.
State* MatchView(const M4& native,bool* live=nullptr) noexcept {
    State* match=nullptr;
    bool ambiguous=false;
    if(live)*live=false;
    for(int k=0;k<kLocalViews;++k) {
        ViewHistory v;
        if(!TakeViews(k,&v))continue;
        bool mine=false;
        for(int i=0;i<kViewHistory;++i) {
            if(!v.ok[i])continue;
            if(live)*live=true;
            float error=0;for(int j=0;j<16;++j)error+=std::fabs(native.m[j]-v.view[i].m[j]);
            if(std::isfinite(error) && error<0.1f){mine=true;break;}
        }
        if(!mine)continue;
        if(match)ambiguous=true; // Identical camera frames are ambiguous; never borrow another player's model.
        match=&states[k];
    }
    return ambiguous ? nullptr : match;
}
State* ViewState(const void* view) noexcept {
    if(!view || !Readable(view,0x60)) {
        // Test/legacy single-view submissions without native parameters remain unambiguous only with one camera.
        State* only=nullptr;int cameras=0;
        DrawSnap scratch;
        for(int k=0;k<kLocalViews;++k) {
            const DrawSnap* const s=SnapshotOf(k,&scratch);
            if(!s || !s->hasCam)continue;
            ++cameras;if(s->on)only=&states[k];
        }
        return cameras==1 ? only : nullptr;
    }
    M4 native;std::memcpy(native.m,static_cast<const unsigned char*>(view)+0x20,64);
    // The draws' own cache (render thread): the owner holds while no camera submitted, or retired, a view since.
    thread_local M4 cached{};
    thread_local std::uint64_t cachedRevision[kLocalViews]{};
    thread_local bool cachedOk=false;
    thread_local State* owner=nullptr;
    std::uint64_t revision[kLocalViews];
    bool settled=true;
    for(int k=0;k<kLocalViews;++k){revision[k]=published[k].views.Revision();settled=settled && !(revision[k]&1);}
    if(cachedOk && settled && std::memcmp(cachedRevision,revision,sizeof(revision))==0 && std::memcmp(cached.m,native.m,64)==0)return owner;
    bool live=false;
    owner=MatchView(native,&live);
    for(int k=0;settled && k<kLocalViews;++k)settled=revision[k]==published[k].views.Revision();
    cached=native;std::memcpy(cachedRevision,revision,sizeof(revision));cachedOk=settled;
    if(Cfg().debug && At<int>(view,4)==0) {
        thread_local ULONGLONG logged=0;thread_local unsigned matched=0,unmatched=0;
        if(owner)++matched;else if(live)++unmatched;
        const ULONGLONG now=GetTickCount64();
        if(now-logged>=5000){Log("FP view routing: matched %u, unmatched %u main-view matrices",matched,unmatched);matched=unmatched=0;logged=now;}
    }
    return owner;
}
using CreateFn=void*(__fastcall*)(void*,void*,void*,void*);
std::atomic<bool> toggled{false};   // read by FirstPersonGunnerSight on the draw thread too
// One physical key still toggles the shared preference once. Gestures themselves
// belong to a camera's actual human/control identity, so another local player's
// map or controlled body cannot cancel them. Delayed camera passes share a press
// serial rather than relying on which viewport happens to update first.
std::uint64_t keyPress=0,keyConsumed=0;
bool keyPhysicalDown=false;
const unsigned char* keyClaimHuman=nullptr;
const void* keyClaimControl=nullptr;
int passLog[2][6]{};   // the body's draws, the weapons' in hand, by pass
ULONGLONG passLogAt=0;

bool KeyInputAllowed(const unsigned char* human) noexcept {
    if(MapHoldsHumanKeys(human))return false;
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}

bool IsSoldier(const unsigned char* h) noexcept {
    const auto vt=At<const unsigned char*>(h,0);
    for(unsigned v:kSoldierVts)if(vt==image+v)return true;
    return soldier::IsZwVtable(vt);   // classes 4 / 5 (their own vtables, src/soldier_factory.h)
}

M4 MatrixAt(const unsigned char* p) noexcept { M4 m;std::memcpy(m.m,p,sizeof(m.m));return m; }

// The bone record named `name` (exactly) in a skeleton instance, else nullptr.
const unsigned char* BoneNamed(const unsigned char* inst,const wchar_t* name) noexcept {
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    const auto n=At<std::int32_t>(inst,kInstCount);
    if(!bones || n<=0 || n>kMostBones)return nullptr;
    for(std::int32_t i=0;i<n;++i) {
        const unsigned char* rec=bones+static_cast<std::size_t>(i)*kBoneStride;
        const auto nm=At<const wchar_t*>(rec,0);
        if(nm && std::wcscmp(nm,name)==0)return rec;
    }
    return nullptr;
}

bool ArmBone(const wchar_t* name) noexcept {
    if(!name)return false;
    for(const wchar_t* p:kArmBones)if(std::wcsncmp(name,p,std::wcslen(p))==0)return true;
    return false;
}

// The stock step put the camera far off and high over the soldier (the Air Raider's strike view, measured: +0x224 is 1
// for the Air Raider all the time, so it does not tell): the stock view stays. Called before this file moves the eye.
bool GadgetView(const unsigned char* cam,const unsigned char* h) noexcept {
    if(At<const unsigned char*>(h,0)!=image+kSoldierVts[3] || h[kRagdoll])return false;
    const float* eye=reinterpret_cast<const float*>(cam+kCamEyeRow);
    const float* at=reinterpret_cast<const float*>(h+kPos);
    const float d[3]={eye[0]-at[0],eye[1]-at[1],eye[2]-at[2]};
    return d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>kGadgetFar*kGadgetFar && d[1]>kGadgetHigh;
}

// In a vehicle, why its own view keeps the camera (nullptr: none does): the high view over the round's fall and its
// way back (turretcam.cpp), the seat's mounted optic (sightzoom.cpp: War Thunder's gunner sight, at every
// magnification while first person is on: the view on the gun, its reticle; the seats without one see from their
// cockpit or station monitor).
// A seat without its cockpit's eye (no vc_eye_ marker: fp_vehicle.cpp) keeps the stock camera too, as a reason here:
// found only in the camera step (Ride), it turned first person on and off again every frame (measured 2026-10-14: the
// gunship's gun seat, "FP view on" / "back to the stock camera" 190 times a minute).
const char* VehicleYields(unsigned char* h) noexcept {
    const void* v=At<const void*>(h,kHumanVehicle);
    if(HighCamOn(v) || TurretCamHighTransition(v))return "the high view";
    if(SightZoomMounted(v))return "the gunner's sight";   // at 1x too in first person (FirstPersonGunnerSight)
    float eye[3];
    RideView ride{};
    if(!VehicleEye(h,eye,&ride))return "no cockpit in this seat";
    return nullptr;
}

// Why this machine's player is not to be seen in first person through `cam` now (nullptr: they are).
const char* NotWanted(const unsigned char* cam,unsigned char* h) noexcept {
    const Config& c=Cfg();
    if(!camOk || !drawOk)return "hooks unavailable";
    if(!c.enabled || !c.firstPerson || !toggled)return "off";
    if(!h || !IsSoldier(h))return "no soldier";
    if(At<const void*>(cam,kCamTarget)!=h && At<const void*>(cam,kCamTargetRef)!=h)return "another camera";
    if(h[kDead])return "dead";
    if(!HumanOnFoot(h))return c.fpVehicle ? VehicleYields(h) : "riding";
    if(GadgetView(cam,h))return "a class gadget's view";
    return nullptr;
}

bool Wanted(const unsigned char* cam,unsigned char* h) noexcept {
    const char* why=NotWanted(cam,h);
    static ULONGLONG at=0;
    if(why && toggled && h && Cfg().debug && GetTickCount64()-at>=5000) {
        at=GetTickCount64();
        Log("FP not on camera %p: %s (special view %d, vtable +0x%llX)",static_cast<const void*>(cam),why,
            At<std::int32_t>(h,kSpecialView),static_cast<unsigned long long>(At<const unsigned char*>(h,0)-image));
    }
    return !why;
}

// Whether a vehicle the player rides uses the key `vk` itself: the Sazabi's keys (sazabi.cpp; its melee is V too).
bool KeyTaken(const unsigned char* h,int vk) noexcept {
    const Config& c=Cfg();
    if(HumanOnFoot(h))return false;
    const auto* vehicle=At<const unsigned char*>(h,kHumanVehicle);
    if(!vehicle)return false;
    const void* vt=At<const void*>(vehicle,0);
    if(c.nixMelee && vk==c.nixMeleeKey && (vt==image+0x17DD440 || vt==image+0x17DA960))return true;
    if(!IsSazabi(vehicle))return false;
    return vk==c.sazabiMeleeKey || vk==c.sazabiGuardKey || vk==c.sazabiFunnelKey || vk==c.sazabiCannonKey ||
           vk==c.sazabiDashKey || vk==c.sazabiDescendKey || vk==c.sazabiLockKey;
}

// The key switches first person on foot and in a vehicle (one switch: the user, 2026-10-13, "共用"), on its release:
// held while boarding it chose the gunship's gunner seat (GunshipGunnerKey, V too, playerjet.cpp), so a press over
// which the player got in or out switches nothing (it used to switch on the press, the boarding with it). Where the
// vehicle uses the key itself (KeyTaken) it is that vehicle's: the switch stays as it was set before boarding.
bool ToggleDown() noexcept {
    const Config& c=Cfg();
    const bool down=c.firstPersonKey>0 && (edf::AsyncKey(c.firstPersonKey)&0x8000)!=0;
    if(down && drawOwner[0] && !drawOwnerToldOnKey && c.enabled && c.firstPerson) {
        drawOwnerToldOnKey=true;
        Log("FP key 0x%X: first person is off, the model draw is %s's (another first-person mod)",c.firstPersonKey,drawOwner);
    }
    if(down && !keyPhysicalDown){if(++keyPress==0)++keyPress;keyClaimHuman=nullptr;keyClaimControl=nullptr;}
    keyPhysicalDown=down;
    return down;
}
void ResetToggleGestures() noexcept {
    ToggleDown();keyConsumed=keyPress;keyClaimHuman=nullptr;keyClaimControl=nullptr; // consume any in-flight press
}
bool BindToggle(const unsigned char* human,bool down) noexcept {
    auto& key=Current().key;
    const void* control=human && Readable(human,kSelfCtrl+8) ? At<const void*>(human,kSelfCtrl) : nullptr;
    if(!human || !control){key.was=false;key.cancelled=down;key.press=0;return false;}
    if(key.human!=human || key.control!=control) {
        const bool replaced=key.human!=nullptr;
        key=KeyGesture{};key.human=human;key.control=control;key.cancelled=replaced && down;
    }
    return true;
}
void CancelToggle(const unsigned char* human) noexcept {
    const bool down=ToggleDown();
    if(human)BindToggle(human,down);
    Current().key.was=false;Current().key.cancelled=down;
}
void Toggle(const unsigned char* human) noexcept {
    const Config& c=Cfg();
    const bool down=ToggleDown();
    if(!BindToggle(human,down))return;
    auto& key=Current().key;
    // Ownership loss cancels only this camera's gesture. Keep its cancellation
    // through the map's close/drain or enemy-control exit until physical release.
    if(!c.enabled || !c.firstPerson || !camOk || !drawOk || !KeyInputAllowed(human) || KeyTaken(human,c.firstPersonKey)) {
        key.was=false;key.cancelled=down;return;
    }
    if(key.cancelled){if(!down)key.cancelled=false;return;}
    const bool riding=!HumanOnFoot(human);
    if(down && !key.was) {
        key.rode=riding;key.press=keyPress;
        if(!keyClaimHuman){keyClaimHuman=human;keyClaimControl=key.control;}
    }
    if(!down && key.was && key.rode==riding && key.press==keyPress && key.press!=keyConsumed &&
       keyClaimHuman==human && keyClaimControl==key.control) {
        keyConsumed=key.press;
        const bool on=!toggled.load();toggled.store(on);Log("FP %s (key 0x%X)",on ? "on" : "off",c.firstPersonKey);
    }
    key.was=down;
}

void Gather(unsigned char* h) noexcept {
    Current().body=h+kBodyModel;Current().bodyCtrl=At<const void*>(h,kSelfCtrl);
    Current().weaponCount=0;
    const auto list=At<unsigned char* const*>(h,kWeapons);
    const auto n=At<std::uint64_t>(h,kWeaponCount);
    if(!list || n>kMostWeapons)return;
    for(std::uint64_t i=0;i<n;++i) {
        if(!list[i])continue;
        const unsigned char* model=list[i]+kWeaponModel;
        Current().weapons[Current().weaponCount]=model;Current().weaponCtrls[Current().weaponCount++]=At<const void*>(list[i],kSelfCtrl);
        HookDrawOf(At<void**>(model,0));   // a weapon's model class may be its own (its slot 1 still the stock draw)
    }
}

const unsigned char* SetWeapon(const unsigned char* h,std::uint64_t k) noexcept {
    const auto sets=At<const unsigned char*>(h,kSets);
    if(!sets)return nullptr;
    const auto entry=At<unsigned char* const*>(sets+k*kSetStride,kSetWeapon);
    return entry ? *entry : nullptr;
}

fpmotion::Move MoveOf(std::uint32_t act) noexcept {
    for(std::uint32_t v:kRolls)if(act==v)return fpmotion::Move::roll;
    for(std::uint32_t v:kSprints)if(act==v)return fpmotion::Move::sprint;
    for(std::uint32_t v:kDashes)if(act==v)return fpmotion::Move::dash;
    return fpmotion::Move::none;
}

float Wrap(float a) noexcept {
    while(a>3.14159265f)a-=6.2831853f;
    while(a<-3.14159265f)a+=6.2831853f;
    return a;
}

// The recoil a shot of `w` kicks with (0.3..1 from its FireRecoil).
float RecoilOf(const unsigned char* w) noexcept {
    const float r=At<float>(w,kFireRecoil);
    return std::isfinite(r) ? 0.3f+0.7f*std::fmin(std::fabs(r),1.0f) : 0.5f;
}

// One hand's weapon this frame: its shots, and the frames its reload has left (`*reload`, the larger of the hands').
// The reload is the game's own count (+0xE68 while the state is 3 or 4), not ours from ReloadTime at the state's start:
// that one ran on through a reload cut short, a weapon switch or the second hand's pause, and missed the _finish.
void Hand(const unsigned char* w,std::uint64_t k,std::int32_t shots,std::int32_t fire,fpmotion::Cue& c,int* reload) noexcept {
    const std::int32_t d=shots-Current().shots[k];
    int fired=d>0 && d<10 ? d : 0;
    Current().sampledShots+=fired;
    float recoil=RecoilOf(w);
    const int hand=HandOfModel(w+kWeaponModel);
    if(hand>=0) {
        auto& event=Current().shotEvent[hand];
        if(event.weapon==w){Current().notifiedShots+=event.count;fired=(std::max)(fired,event.count);recoil=std::fmax(recoil,event.recoil);event=State::ShotEvent{};}
    }
    if(fired){c.shots+=fired;c.recoil=std::fmax(c.recoil,recoil);}
    const std::int32_t left=fire==3 || fire==4 ? At<std::int32_t>(w,kReloadLeft) : 0;
    if(left>0)*reload=(std::max)(*reload,left<kMostReloadFrames ? left : kMostReloadFrames);
    if(fire==3 && Current().fire[k]!=3 && Cfg().debug)
        Log("FP reload %d of %d frames (FireRecoil %.3f)",left,At<std::int32_t>(w,kReloadTime),At<float>(w,kFireRecoil));
}

// The hands' weapons this frame: shots, a reload started, a switch.
void Weapons(const unsigned char* h,fpmotion::Cue& c) noexcept {
    Current().sampledShots=Current().notifiedShots=0;
    int reload=0;
    auto n=At<std::uint64_t>(h,kSetCount);
    if(n>kMostSets)n=kMostSets;
    for(std::uint64_t k=0;k<n;++k) {
        const unsigned char* w=SetWeapon(h,k);
        if(w && h[kTrigger+k])c.firing=true;
        const std::int32_t shots=w ? At<std::int32_t>(w,kShotCount) : 0,fire=w ? At<std::int32_t>(w,kFireState) : 0;
        if(Current().have && w!=Current().held[k] && Current().held[k])c.switched=true;
        if(Current().have && w && w==Current().held[k])Hand(w,k,shots,fire,c,&reload);
        Current().held[k]=w;Current().shots[k]=shots;Current().fire[k]=fire;
    }
    Current().reloadLeft=reload;
}

// What the soldier did since the last frame (fp_motion.h Cue), the readings kept for the next.
fpmotion::Cue Cues(const unsigned char* h) noexcept {
    fpmotion::Cue c{};c.sway=Cfg().fpSway;
    const float pitch=At<float>(h,kLook),yaw=At<float>(h,kLook+4);
    float pos[3];
    std::memcpy(pos,h+kPos,12);
    const std::int32_t ground=At<std::int32_t>(h,kGroundFrames);
    const std::uint32_t act=At<std::uint32_t>(h,kActLimit);
    c.grounded=h[kSupport]==2;   // CharacterControl_Walk support: 2 on the ground, 1 sliding, 0 in the air (0x573F7C)
    if(Current().have) {
        c.lookYaw=Wrap(yaw-Current().yaw);
        c.lookPitch=-(pitch-Current().pitch);
        const float dx=pos[0]-Current().pos[0],dz=pos[2]-Current().pos[2];
        c.speed=std::sqrt(dx*dx+dz*dz);
        if(c.speed>3.0f)c.speed=0.0f;   // a warp, not a walk
        if(ground>0 && Current().groundFrames==0 && Current().vy<0.0f)c.fallSpeed=-Current().vy;
        Current().vy=pos[1]-Current().pos[1];
        if(act!=Current().act && Cfg().debug)
            Log("FP act 0x%X -> 0x%X (state %p / %p)",Current().act,act,At<const void*>(h,0x1F00),At<const void*>(h,0x2458));
    }
    Weapons(h,c);
    c.reloading=Current().reloadLeft>0;
    c.move=MoveOf(act);
    Current().pitch=pitch;Current().yaw=yaw;std::memcpy(Current().pos,pos,12);Current().groundFrames=ground;Current().act=act;Current().have=true;
    return c;
}

// The motion this frame about each hand's pivot (right is -x in the camera's frame: x, yaw and roll mirrored).
void Motion(const unsigned char* h,const float (*pivot)[3]) noexcept {
    const auto cue=Cues(h);
    if(Cfg().debug){Current().probeSpeed=std::fmax(Current().probeSpeed,cue.speed);Current().probeAir+=!cue.grounded;++Current().probeFrames;}
    const fpmotion::Pose p=fpmotion::Advance(Current().motion,cue);
    if(Cfg().debug && cue.shots)Log("FP recoil: shots %d (counter %d events %d), strength %.3f, back %.4f pitch %.4f",
                                  cue.shots,Current().sampledShots,Current().notifiedShots,cue.recoil,p.z,p.pitch);
    for(int hand=kRight;hand<=kLeft;++hand)Current().moved[hand]=fpview::MotionMatrix(-p.x,p.y,p.z,p.pitch,-p.yaw,-p.roll,pivot[hand]);
}

// A model's root bone as it will be drawn (its base LOD's draw pose, bone 0).
bool RootPose(const unsigned char* model,M4* out) noexcept {
    const auto inst=At<const unsigned char*>(model,kBaseLod+kLodInst);
    if(!inst || At<std::int32_t>(inst,kInstCount)<=0)return false;
    const auto pose=At<const unsigned char*>(inst,kInstPose);
    if(!pose)return false;
    *out=MatrixAt(pose);
    return true;
}

// The shot reads muzzle-node bone records (+0xB0), rather than the draw palette. Capture its offset in that
// same native root frame; the draw palette may already belong to a different queued render/update frame.
bool ShotRoot(const unsigned char* model,M4* out) noexcept {
    const auto inst=At<const unsigned char*>(model,kBaseLod+kLodInst);
    if(!inst || At<std::int32_t>(inst,kInstCount)<=0)return false;
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    if(!bones)return false;
    *out=MatrixAt(bones+kBoneWorld);
    return fpview::Finite(*out);
}

// Umbra's place of a model: a box around `eye` (kEyeBox metres each way), or its real bounds (`eye` null: the box the
// update computes from the bones, 0x11005E0 at the skeleton instance's +0x70 = model+0x110, axes scaled by the extents;
// 0x6C06A0 hands that to 0x11B30C0, which keeps model+0x110 as it is).
// Only a model Umbra knows (its object at +0x10: 0x11B2870, the test 0x68FD00 makes before it moves a weapon; a weapon
// not in hand has none) and a box that is one (finite, sane axes, near the player): a bad one crashed Umbra's
// visibility thread (umbra_sandlot Camera::resolveVisibility, run 6).
bool Placeable(const unsigned char* model,const M4& box) noexcept {
    if(!At<const void*>(model,kUmbraObject) || !fpview::Finite(box))return false;
    for(int r=0;r<3;++r) {
        const float* a=box.m+r*4;
        const float len=std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]);
        if(!(len>1e-4f && len<50.0f))return false;
    }
    const float* at=reinterpret_cast<const float*>(Current().human+kPos);
    const float d[3]={box.m[12]-at[0],box.m[13]-at[1],box.m[14]-at[2]};
    return d[0]*d[0]+d[1]*d[1]+d[2]*d[2]<100.0f*100.0f;
}

void Place(const void* model,const float* eye) noexcept {
    if(!placeOk || !Cfg().fpCulling || !model || !Current().human)return;
    const auto m=static_cast<const unsigned char*>(model);
    const M4 box=MatrixAt(m+kModelBounds);
    if(!Placeable(m,box)) {
        static const void* logged=nullptr;
        if(logged!=model && Cfg().debug && At<const void*>(m,kUmbraObject)){logged=model;Log("FP culling: model %p's box is not one (left alone)",model);}
        return;
    }
    M4 at=box;
    if(eye){at=fpview::Scale(kEyeBox);std::memcpy(at.m+12,eye,12);}
    reinterpret_cast<PlaceFn>(image+kUmbraPlace)(const_cast<void*>(model),at.m);
}

// The body and the weapons in hand around the eye, or (`real`) where they are. The eye is the one this frame is drawn
// from: on a frame without ticks the unlimited frame rate's blend (FrameRateDrawnEye; Umbra culls from the camera the
// render recording projects, render_record.cpp), else the camera's own.
void PlaceAll(bool real) noexcept {
    float drawn[3];
    const float* eye=real ? nullptr :
        FrameRateDrawnEye(Current().cam,drawn) ? drawn : reinterpret_cast<const float*>(Current().cam+kCamEyeRow);
    if(ModelOwnerIs(Current().body,kBodyModel,Current().bodyCtrl))Place(Current().body,eye);
    for(int i=0;i<Current().inHandCount;++i)
        if(ModelOwnerIs(Current().inHand[i],kWeaponModel,Current().inHandCtrls[i]))Place(Current().inHand[i],eye);
}

// The hand weapon `w` hangs in: the name of its mount bone ends in _l for the left (arms_l, armsFlip_l...).
int HandOf(const unsigned char* w) noexcept {
    const auto mount=At<const unsigned char*>(w,kWeaponMount);
    const auto name=mount ? At<const wchar_t*>(mount,0) : nullptr;
    const std::size_t n=name ? std::wcslen(name) : 0;
    return n>=2 && name[n-2]==L'_' && name[n-1]==L'l' ? kLeft : kRight;
}

// Debug=1, once a weapon: its model's class (vtable, draw slot, hooked) and the hand it is taken to be in.
void LogWeapon(const unsigned char* w,int hand) noexcept {
    static const void* logged[16]{};
    static int next=0;
    if(!Cfg().debug)return;
    for(const void* l:logged)if(l==w)return;
    logged[next]=w;next=(next+1)%16;
    const unsigned char* model=w+kWeaponModel;
    void** vt=At<void**>(model,0);
    bool hookedHere=false;
    for(int i=0;i<hookedCount;++i)hookedHere=hookedHere || hooked[i].vtable==vt;
    const auto mount=At<const unsigned char*>(w,kWeaponMount);
    const auto name=mount ? At<const wchar_t*>(mount,0) : nullptr;
    const M4 box=MatrixAt(model+kModelBounds);
    float axis[3];
    for(int r=0;r<3;++r)axis[r]=std::sqrt(box.m[r*4]*box.m[r*4]+box.m[r*4+1]*box.m[r*4+1]+box.m[r*4+2]*box.m[r*4+2]);
    Log("FP weapon %p: vtable +0x%llX (weapon +0x%llX) draw slot +0x%llX hooked=%d mount %ls -> %s hand, umbra %p, box %.2f x %.2f x %.2f",
        static_cast<const void*>(w),static_cast<unsigned long long>(reinterpret_cast<unsigned char*>(vt)-image),
        static_cast<unsigned long long>(At<const unsigned char*>(w,0)-image),
        static_cast<unsigned long long>(static_cast<unsigned char*>(vt[kModelDrawSlot])-image),hookedHere,
        name ? name : L"?",hand==kLeft ? "left" : "right",At<const void*>(model,kUmbraObject),axis[0],axis[1],axis[2]);
}

bool StillPlayers(const void* model,const void* control) noexcept {
    for(int i=0;i<Current().weaponCount;++i)if(Current().weapons[i]==model && Current().weaponCtrls[i]==control && ModelOwnerIs(model,kWeaponModel,control))return true;
    return false;
}

// The batches back: of the weapons no longer in hand (all: `all`), into those still the player's.
void Rebatch(bool all) noexcept {
    for(Unbatched& u:Current().unbatched) {
        if(!u.model)continue;
        if(!ModelOwnerIs(u.model,kWeaponModel,u.ctrl)){u=Unbatched{};continue;}
        if(!all && HandOfModel(u.model)>=0)continue;
        if(StillPlayers(u.model,u.ctrl) && !At<void*>(u.model,kBatch))Put<void*>(const_cast<void*>(u.model),kBatch,u.batch);
        u=Unbatched{};
    }
}

// The weapons in hand out of their batches (kept).
void Unbatch() noexcept {
    for(int i=0;i<Current().inHandCount;++i) {
        if(!ModelOwnerIs(Current().inHand[i],kWeaponModel,Current().inHandCtrls[i]))continue;
        void* const batch=At<void*>(Current().inHand[i],kBatch);
        if(!batch)continue;
        for(Unbatched& u:Current().unbatched) {
            if(u.model)continue;
            u=Unbatched{Current().inHand[i],batch,Current().inHandCtrls[i]};
            Put<void*>(const_cast<void*>(Current().inHand[i]),kBatch,nullptr);
            if(Cfg().debug)Log("FP weapon model %p out of its batch %p",Current().inHand[i],batch);
            break;
        }
    }
}

// The weapons in hand and, for each hand, the root of its weapon as it will be drawn (the draw pose's bone 0:
// 0x1100B90 writes the weapon's matrix to its first bone record, 0x1100F10 copies it into the draw pose).
void Hands(const unsigned char* h,M4* anchor,bool* anchored) noexcept {
    anchored[kRight]=anchored[kLeft]=false;
    Current().inHandCount=0;
    auto n=At<std::uint64_t>(h,kSetCount);
    if(n>kMostSets)n=kMostSets;
    bool armed[kMostSets]{},hidden[kMostSets]{};
    for(std::uint64_t k=0;k<n;++k) {
        const unsigned char* w=SetWeapon(h,k);
        if(!w)continue;
        // The third person hides it (0x696150 with 0: a switch, an appeal "0"): neither drawn nor posed here, as there.
        armed[k]=true;hidden[k]=At<std::uint8_t>(w,kWeaponShown)==0;
        if(hidden[k])continue;
        const int hand=HandOf(w);
        Current().inHand[Current().inHandCount]=w+kWeaponModel;Current().inHandCtrls[Current().inHandCount]=At<const void*>(w,kSelfCtrl);Current().handOf[Current().inHandCount++]=hand;
        LogWeapon(w,hand);
        if(!anchored[hand])anchored[hand]=RootPose(w+kWeaponModel,&anchor[hand]);
    }
    const bool native=fpaim::NativeArms(static_cast<int>(n),armed,hidden);
    if(native!=Current().nativeArms)Log("FP %s",native ? "a stock action: its weapons hidden, the arms as it poses them" : "the stock action over: the viewmodel again");
    Current().nativeArms=native;
}

// The hand a weapon model is in, -1: not in hand.
int HandOfModel(const void* model) noexcept {
    for(int i=0;i<Current().inHandCount;++i)if(Current().inHand[i]==model && ModelOwnerIs(model,kWeaponModel,Current().inHandCtrls[i]))return Current().handOf[i];
    return -1;
}

// A flash owns its muzzle-to-weapon transform, captured at that shot. The native muzzle matrix is rewritten only
// when the gun fires (and reused by the next shot), so keeping its pointer and multiplying it by a later T makes
// the old world position drift against a moving weapon. Rebuild from the live weapon root instead.
void Flashes() noexcept {
    for(Flash& f:Current().flashes) {
        if(!f.model)continue;
        if(HandOfModel(f.model)!=f.hand){f.model=nullptr;continue;}   // never read a removed weapon's pose
        M4 root;
        if(Current().viewOk[f.hand] && RootPose(static_cast<const unsigned char*>(f.model),&root))
            std::memcpy(f.m,fpview::Mul(fpview::Mul(f.local,root),Current().view[f.hand]).m,64);
    }
}

// A shot's flash about to be made for weapon `w`: in first person, its matrix pointer is one of the Current().flashes'.
Flash* Relocate(unsigned char* w) noexcept {
    const int hand=Current().on ? HandOfModel(w+kWeaponModel) : -1;
    if(hand<0 || !Current().viewOk[hand])return nullptr;
    const auto src=At<const float*>(w,kFlashMatrix);
    if(!src)return nullptr;
    M4 root,inverse;
    if(!ShotRoot(w+kWeaponModel,&root) || !fpview::InverseAffine(root,&inverse))return nullptr;
    Flash* free=nullptr;
    for(int k=0;k<kFlashSlots;++k) {
        Flash& candidate=Current().flashes[(Current().flashNext+k)%kFlashSlots];
        if(candidate.model || candidate.effect)continue; // never rebind a matrix an older effect still reads
        free=&candidate;Current().flashNext=(Current().flashNext+k+1)%kFlashSlots;break;
    }
    if(!free)return nullptr;   // native flash, rather than another live shot's matrix
    Flash& f=*free;
    const M4 shot=MatrixAt(reinterpret_cast<const unsigned char*>(src));
    f.local=fpview::Mul(shot,inverse);f.model=w+kWeaponModel;f.effect=nullptr;f.hand=hand;
    std::memcpy(f.m,fpview::Mul(shot,Current().view[hand]).m,64);
    Put<const float*>(w,kFlashMatrix,f.m);
    return &f;
}

// The view and the shot agree only this far (cos 20 deg): past it the camera is not following the aim frame (a special
// view the native camera turns by angles, cam+0x3F0) and the shot is left native.
constexpr float kAimCamAgree=0.94f;
// One local round of `weapon` (in this state's hand) from its muzzle entry `muzzle` (0x696FD0's own pick: the index
// modulo the count, entries 0xF0 apart at [+0x1D0]) turned onto the point the view meets (fp_aim.h Converge): the
// direction the aim frame has now (what the next frame shows; the shot's own mode-0 rows come from it, 0x6969A0), the
// eye where this step's ease puts it on the body as it is now, the map's first hit along the view (MapRay: terrain and
// buildings, not characters). `out` gets the rows to put back after the shot.
bool AimShot(const unsigned char* h,unsigned char* weapon,unsigned muzzle,FpShotAim* out) noexcept {
    const auto count=At<std::uint64_t>(weapon,edf::kMuzzleCount);
    const auto list=At<unsigned char*>(weapon,edf::kMuzzles);
    if(!list || count==0 || count>64)return false;
    unsigned char* const entry=list+(muzzle%count)*edf::kMuzzleStride;
    float* const rows=reinterpret_cast<float*>(entry+kShotRows);
    const M4 aim=MatrixAt(h+kAim);
    float dir[3]={aim.m[8],aim.m[9],aim.m[10]};
    if(!fpaim::Unit3(dir) || fpaim::Dot(dir,Current().aimCamDir)<kAimCamAgree)return false;
    float eye[3];
    fpview::EyeWorld(MatrixAt(h+kBodyFrame),Current().eyeLocal,eye);
    State& c=Current();
    bool same=c.aimHitHave;
    for(int i=0;i<3 && same;++i)same=std::fabs(c.aimHitEye[i]-eye[i])<1e-3f && std::fabs(c.aimHitDir[i]-dir[i])<1e-4f;
    if(!same) {
        const float to[3]={eye[0]+dir[0]*fpaim::kFar,eye[1]+dir[1]*fpaim::kFar,eye[2]+dir[2]*fpaim::kFar};
        float at[3];
        c.aimHit=MapRay(eye,to,at);
        std::memcpy(c.aimHitEye,eye,12);std::memcpy(c.aimHitDir,dir,12);c.aimHitHave=true;
    }
    float turned[12];
    std::memcpy(turned,rows,sizeof(turned));
    if(fpaim::Converge(turned,rows+12,eye,dir,c.aimHit)!=fpaim::Result::turned)return false;
    std::memcpy(out->saved,rows,sizeof(out->saved));out->rows=rows;
    std::memcpy(rows,turned,sizeof(turned));
    return true;
}

// A round of `weapon` (heli.cpp's hook on 0x696FD0, every weapon class's one shot entry, after the round): for this
// machine's first person, the hand that weapon is in takes a shot for its kick (Kicks) and its recoil (Hand), whether or
// not the weapon has a muzzle flash.
void Shot(const unsigned char* weapon) noexcept {
    const int hand=Current().on && !Current().overridden ? HandOfModel(weapon+kWeaponModel) : -1;
    if(hand<0)return;
    auto& event=Current().shotEvent[hand];
    if(event.weapon!=weapon)event=State::ShotEvent{weapon,0,0};
    if(event.count<3)++event.count;
    event.recoil=RecoilOf(weapon);
    if(Current().shotsTold[hand]<1000)++Current().shotsTold[hand];
}

// The start of a line `start` (x, y, z, w) moved through T into `out` when it is the player's in first person.
bool MovedStart(const float* start,float* out) noexcept {
    const int hand=Current().viewOk[kRight] ? kRight : kLeft;
    if(!Current().on || !Current().viewOk[hand] || !Current().human)return false;
    const float* at=reinterpret_cast<const float*>(Current().human+kPos);
    const float d[3]={start[0]-at[0],start[1]-at[1]-kChestUp,start[2]-at[2]};
    if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>kAimLineReach*kAimLineReach)return false;
    fpview::Point(Current().view[hand],start,out);
    out[3]=start[3];
    return true;
}

using LineFn=void*(__fastcall*)(void*,const float*,const float*,const float*);
void* __fastcall AimLineHook(void* line,const float* start,const float* velocity,const float* gravity) {
    alignas(16) float moved[4];
    const float* from=start;
    State* before=selected;
    __try {
        int matches=0;
        for(auto& state:states)if(state.on) {
            selected=&state;float candidate[4];
            if(MovedStart(start,candidate)){++matches;std::memcpy(moved,candidate,16);}
        }
        selected=before;if(matches==1)from=moved;
    } __except(EXCEPTION_EXECUTE_HANDLER){from=start;}
    selected=before;
    return reinterpret_cast<LineFn>(image+kAimLineBuild)(line,from,velocity,gravity);
}

// The factory returns the raw GameObject, and every supported MuzzleFlashBase descendant borrows +0x120's
// matrix until its real deleting destructor. Track both routes: Umbra's secondary destructor thunk jumps straight
// to the primary body, so hooking only the primary vtable would miss that route. Native profile is audited offline.
struct FlashClass {
    unsigned vtable,dtor,umbra,umbraDtor;
    void* next=nullptr;void* umbraNext=nullptr;
};
FlashClass flashClasses[]={
    {0x17A5F98,0x2BA580,0,0},           // MuzzleFlashBase
    {0x17A6068,0x2BAED0,0,0},           // EfsMuzzleFlash
    {0x17A6158,0x2BBA10,0x17A61C0,0x2BBA04}, // LaserMuzzleFlash01
    {0x17A6268,0x2BCCF0,0x17A62D0,0x2BCCE4}, // LaserMuzzleFlash02
    {0x17A6378,0x2BE660,0x17A63E0,0x2BE654}, // LaserMuzzleFlash03
    {0x17A6478,0x2BF990,0x17A64E0,0x2BF984}, // MuzzleFlash01
    {0x17A6578,0x2C0A70,0x17A65E0,0x2C0A64}, // MuzzleFlash02
    {0x17A6678,0x2C1800,0,0},           // MuzzleFlashRailGun
    {0x17A6880,0x2C3120,0x17A68E8,0x2C3114}, // PileBunkerMuzzleFlash01
    {0x17A6978,0x2C3FB0,0x17A69E0,0x2C3F98}, // TestMuzzleFlash
};
using FlashDtorFn=void*(__fastcall*)(void*,unsigned);
void RetireFlash(const void* effect) noexcept {
    for(auto& state:states)for(auto& f:state.flashes)if(f.effect==effect){f.effect=nullptr;f.model=nullptr;}
}
template<int Class> void* __fastcall FlashDtorHook(void* effect,unsigned flags) {
    RetireFlash(effect);
    return reinterpret_cast<FlashDtorFn>(flashClasses[Class].next)(effect,flags);
}
template<int Class> void* __fastcall FlashUmbraDtorHook(void* object,unsigned flags) {
    RetireFlash(static_cast<unsigned char*>(object)-0x130);
    return reinterpret_cast<FlashDtorFn>(flashClasses[Class].umbraNext)(object,flags);
}
const FlashDtorFn flashDtorHooks[]={
    &FlashDtorHook<0>,&FlashDtorHook<1>,&FlashDtorHook<2>,&FlashDtorHook<3>,&FlashDtorHook<4>,
    &FlashDtorHook<5>,&FlashDtorHook<6>,&FlashDtorHook<7>,&FlashDtorHook<8>,&FlashDtorHook<9>,
};
const FlashDtorFn flashUmbraDtorHooks[]={
    &FlashUmbraDtorHook<0>,&FlashUmbraDtorHook<1>,&FlashUmbraDtorHook<2>,&FlashUmbraDtorHook<3>,&FlashUmbraDtorHook<4>,
    &FlashUmbraDtorHook<5>,&FlashUmbraDtorHook<6>,&FlashUmbraDtorHook<7>,&FlashUmbraDtorHook<8>,&FlashUmbraDtorHook<9>,
};
bool HookFlashLifetime(void* effect) noexcept {
    const auto vt=At<const unsigned char*>(effect,0);
    for(auto& c:flashClasses)if(vt==image+c.vtable) {
        const auto index=static_cast<std::size_t>(&c-flashClasses);
        if(!c.next) {
            auto slot=reinterpret_cast<void**>(image+c.vtable)+1;
            if(*slot!=image+c.dtor || !edf::ChainVtableSlot(slot,reinterpret_cast<void*>(flashDtorHooks[index]),&c.next))return false;
        }
        if(c.umbra && !c.umbraNext) {
            if(At<const unsigned char*>(effect,0x130)!=image+c.umbra)return false;
            auto slot=reinterpret_cast<void**>(image+c.umbra);
            if(*slot!=image+c.umbraDtor || !edf::ChainVtableSlot(slot,reinterpret_cast<void*>(flashUmbraDtorHooks[index]),&c.umbraNext))return false;
        }
        return true;
    }
    return false;   // an unknown/custom effect retains its native matrix and ownership
}
// The flash classes by their factory (the class object 0x1194280 gets: vtable Factory@<class>, slot 2 makes one) and
// the layout of what each constructor reads from MuzzleFlash_CustomParameter (fp_flash.h; docs/re/fp-render-re.md §5.2).
// No layout: its sizes are not known to be read that way (EfsMuzzleFlash plays an effect file; the rail gun's and the
// pile bunker's lists are colours and timings, not verified), so it stays native.
struct FlashFactory { unsigned vtable; const char* name; const fpflash::Layout* layout; };
constexpr FlashFactory kFlashFactories[]={
    {0x17A63F8,"MuzzleFlash01",&fpflash::kBeams},
    {0x17A64F8,"MuzzleFlash02",&fpflash::kBeams},
    {0x17A61E8,"LaserMuzzleFlash02",&fpflash::kBeams},
    {0x17A60D0,"LaserMuzzleFlash01",&fpflash::kSprite},
    {0x17A6308,"LaserMuzzleFlash03",&fpflash::kSprite},
    {0x17A6000,"EfsMuzzleFlash",nullptr},
    {0x17A65F8,"MuzzleFlashRailGun",nullptr},
    {0x17A6808,"PileBunkerMuzzleFlash01",nullptr},
    {0x17A6900,"TestMuzzleFlash",nullptr},
    {0x17A66F8,"MuzzleSmoke01",nullptr},   // the rocket launchers' smoke (live 2026-10-31: Goliath D1), not a flash
};
constexpr std::size_t kFlashCustom=0x40;   // the parameter block's MuzzleFlash_CustomParameter handle (weapon+0x4C8)
SeenOnce<32> flashLayoutLogged;

// Whether a state of this machine takes the flash `param` is about to be made for over (FlashCreateHook relocates it):
// the player's weapon in hand, first person on, that hand's T built.
bool TakesFlash(void* param) noexcept {
    State* before=selected;
    bool take=false;
    const auto weapon=static_cast<unsigned char*>(param)-kFlashParam;
    for(auto& state:states)if(state.on && !state.overridden) {
        selected=&state;
        const int hand=HandOfModel(weapon+kWeaponModel);
        if(hand>=0){take=Current().viewOk[hand];break;}
    }
    selected=before;
    return take;
}

// The native create with the first person's size and brightness in its parameters for that one call (fp_flash.h); the
// document is put back before anything else runs.
void* CreateFlash(void* factory,void* a,void* cls,void* param,bool scaled) {
    fpflash::Edit edit{};
    if(scaled) {
        const auto vt=At<const unsigned char*>(cls,0);
        const FlashFactory* known=nullptr;
        for(const auto& f:kFlashFactories)if(vt==image+f.vtable)known=&f;
        const auto key=static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(vt));
        const auto readable=[](const void* p,std::size_t n,bool w){return Readable(p,n,w);};
        if(known && known->layout) {
            // The flash draws its geometry through its world matrix, which Relocate makes shot·T: it already shrinks
            // with the gun (fp-render-re.md §5.2), so the size is FirstPersonFlashScale alone.
            const double size=Cfg().fpFlashScale;
            if(!fpflash::Scale(static_cast<const unsigned char*>(param)+kFlashCustom,*known->layout,size,Cfg().fpFlashBright,&edit,readable) &&
               flashLayoutLogged.Check(key)==SeenOnce<32>::Verdict::fresh)
                Log("FP flash %s: its MuzzleFlash_CustomParameter is not the %s layout, native size and brightness",known->name,known->layout->name);
        } else if(flashLayoutLogged.Check(key)==SeenOnce<32>::Verdict::fresh) {
            Log("FP flash %s (factory +0x%llX): no size/brightness layout known, native",known ? known->name : "of an unknown class",
                static_cast<unsigned long long>(vt ? vt-image : 0));
        }
    }
    void* effect=nullptr;
    __try { effect=reinterpret_cast<CreateFn>(image+kEffectCreate)(factory,a,cls,param); }
    __finally { fpflash::Restore(edit); }
    return effect;
}

void* __fastcall FlashCreateHook(void* factory,void* a,void* cls,void* param) {
    // Keep native creation/shot world transforms intact. Only after a supported effect and its destructor exist
    // does it borrow one of our matrices; a rejected custom class or a full pool remains entirely native.
    bool scaled=false;
    __try { scaled=TakesFlash(param); } __except(EXCEPTION_EXECUTE_HANDLER){scaled=false;}
    void* const effect=CreateFlash(factory,a,cls,param,scaled);
    if(!effect)return effect;
    State* before=selected;
    __try {
        auto weapon=static_cast<unsigned char*>(param)-kFlashParam;
        for(auto& state:states)if(state.on && !state.overridden) {
            selected=&state;
            if(HandOfModel(weapon+kWeaponModel)<0)continue;
            if(HookFlashLifetime(effect)) {
                const auto native=At<const float*>(weapon,kFlashMatrix);
                if(auto f=Relocate(weapon)){f->effect=effect;Put<const float*>(effect,0x120,f->m);}
                Put<const float*>(weapon,kFlashMatrix,native);
            }
            break;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    selected=before;
    return effect;
}

// Debug=1: what the viewmodel is built from, every 5 s (every half second through a reload).
void Probe(const bool* anchored,const M4* anchor,const M4& camera) noexcept {
    if(!Cfg().debug)return;
    // The steadiness (docs/re/fp-render-re.md §17): each hand's weapon root in the camera's own frame (x left, y up, z
    // ahead) frame to frame, the most it moved in a frame over the window.
    M4 inverse;
    const bool invOk=fpview::InverseAffine(camera,&inverse);
    float root[2][3]{};
    for(int hand=kRight;hand<=kLeft;++hand) {
        if(!invOk || !anchored[hand] || !Current().viewOk[hand]){Current().probeHave[hand]=false;continue;}
        float world[3];fpview::Point(Current().view[hand],anchor[hand].m+12,world);fpview::Point(inverse,world,root[hand]);
        if(Current().probeHave[hand]) {
            float d[3];fpview::Sub(root[hand],Current().probeRoot[hand],d);
            Current().probeStep[hand]=std::fmax(Current().probeStep[hand],fpview::Length(d));
        }
        std::memcpy(Current().probeRoot[hand],root[hand],12);Current().probeHave[hand]=true;
        // The body's own mount bone (the weapon's root natively is that bone's matrix, fp-render-re.md §8) as drawn,
        // against the weapon's root as drawn, in the root's frame: equal when both were updated in the same step.
        bool flip=false;
        const unsigned char* w=HandWeapon(hand,&flip);
        const auto mount=w ? At<const unsigned char*>(w,kWeaponMount) : nullptr;
        const auto name=mount ? At<const wchar_t*>(mount,0) : nullptr;
        const auto inst=Current().body ? At<const unsigned char*>(Current().body,kBaseLod+kLodInst) : nullptr;
        const auto pose=inst ? At<const float*>(inst,kInstPose) : nullptr;
        const int at=name && inst && pose ? BoneIndex(inst,name) : -1;
        M4 rootInv;
        if(at>=0 && fpview::InverseAffine(anchor[hand],&rootInv)) {
            float off[3];fpview::Point(rootInv,pose+at*16+12,off);
            const float gap=fpview::Length(off);
            Current().probeMountGap[hand]=std::fmax(Current().probeMountGap[hand],gap);
            Current().probeMountLeast[hand]=Current().probeMountHave[hand] ? std::fmin(Current().probeMountLeast[hand],gap) : gap;
            Current().probeMountHave[hand]=true;
        }
    }
    static ULONGLONG at=0;
    const ULONGLONG now=GetTickCount64();
    if(now-at<(Current().reloadLeft>0 ? 500u : 5000u))return;
    at=now;
    const float* eye=reinterpret_cast<const float*>(Current().cam+kCamEyeRow);
    const float* f=camera.m+8;
    const float yaw=std::atan2(f[0],f[2])*57.29578f;
    for(int hand=kRight;hand<=kLeft;++hand) {
        const M4& a=anchor[hand];
        Log("FP probe %s hand: anchored=%d view=%d | root (%.2f,%.2f,%.2f) from the eye | facing %.0f deg | root in the camera (%.3f,%.3f,%.3f), most moved in a frame %.4f | in hand %d, reload %d, act 0x%X",
            hand==kRight ? "right" : "left",anchored[hand],Current().viewOk[hand],a.m[12]-eye[0],a.m[13]-eye[1],a.m[14]-eye[2],
            yaw,root[hand][0],root[hand][1],root[hand][2],Current().probeStep[hand],
            Current().inHandCount,Current().reloadLeft,Current().act);
        if(Current().probeMountHave[hand])
            Log("FP probe %s mount: the body's mount bone from the weapon's root as drawn, %.4f..%.4f m (scaled by nothing: world)",
                hand==kRight ? "right" : "left",Current().probeMountLeast[hand],Current().probeMountGap[hand]);
        Current().probeMountHave[hand]=false;Current().probeMountGap[hand]=0.0f;
        Current().probeStep[hand]=0.0f;
        // What the hold was fitted to before (the Umbra box, world axes) against the weapon's own size, this frame.
        bool flip=false;
        const unsigned char* w=HandWeapon(hand,&flip);
        M4 own;
        if(w && HandBounds(hand,w,&own)) {
            float worldHalf[3],ownHalf[3],before[3]{},after[3]{};
            fpview::HalfSizes(MatrixAt(w+kWeaponModel+kModelBounds),worldHalf);fpview::HalfSizes(own,ownHalf);
            fpview::FitGrip(worldHalf,false,flip,1.0f,before);fpview::FitGrip(ownHalf,false,flip,1.0f,after);
            Log("FP probe %s weapon: Umbra box %.2f x %.2f x %.2f -> fit (%.3f,%.3f,%.3f); own size %.2f x %.2f x %.2f -> fit (%.3f,%.3f,%.3f)",
                hand==kRight ? "right" : "left",worldHalf[0],worldHalf[1],worldHalf[2],before[0],before[1],before[2],
                ownHalf[0],ownHalf[1],ownHalf[2],after[0],after[1],after[2]);
        }
    }
    Log("FP probe camera: submitted %u frames, %u of them not the matrix the viewmodel was built on (most off %.4f)",
        Current().probeSubmits,Current().probeSubmitsOff,Current().probeSubmitOff);
    Log("FP probe order: %u camera steps (thread %u)",Current().probeCamSteps,Current().probeCamThread);
    Current().probeCamSteps=0;
    Log("FP probe motion: %u frames, fastest %.3f m/frame, %u in the air, bob phase %.2f",Current().probeFrames,
        Current().probeSpeed,Current().probeAir,Current().motion.phase);
    Current().probeSubmits=Current().probeSubmitsOff=0;Current().probeSubmitOff=0.0f;
    Current().probeFrames=Current().probeAir=0;Current().probeSpeed=0.0f;
}

// Return only the near-plane value this camera still owns. The outer map/another camera feature may already
// have written its own precision; its latest value must not be replaced. What comes back is the shared clip lease's
// native baseline (view.cpp ViewReturnNear), never a value read off the camera when first person began: that read
// could be the map's raised 0.5..5 m plane (first person re-entered under the open map after enemy control), which
// a later return would then install in third person, cutting the player and the vehicles beside the camera away.
void ReturnNear(unsigned char* cam) noexcept {
    if(!Current().nearSet)return;
    ViewReturnNear(cam,Current().writtenNear);
    Current().nearSet=false;
}

// The camera, the player's state given back: the near clip, the look smoothing.
void Leave() noexcept {
    if(Current().on)FrameRateCameraCut(Current().cam);   // back to the stock camera: no blend across it
    const bool humanOwned=Current().human && ModelOwnerIs(Current().human+kBodyModel,kBodyModel,Current().bodyCtrl);
    if(Current().on && humanOwned){PlaceAll(true);Rebatch(true);}
    if(Current().cam)ReturnNear(Current().cam);
    if(humanOwned && Current().smoothSet)Put<float>(Current().human,kLookSmooth,Current().savedSmooth);
    if(Current().on)Log("FP view back to the stock camera");
    // Keep the camera binding even when first person is off: its independent free-look restore still runs.
    // Its submitted views go with it: a draw still to come of a first-person frame is drawn stock, never routed to a
    // state with no viewmodel published (nor to another player's).
    // `overridden` is the outer owner's (map / TV) fact about this camera, told by FirstPersonCameraOverride only when
    // it changes: first person leaving does not end the map's view. Dropped here, a re-entry under the still-open map
    // (enemy control ending from the map card) took the camera as its own: near plane, batches, Umbra boxes.
    auto cam=Current().cam;const auto applied=Current().cameraApplied;const auto key=Current().key;const bool overridden=Current().overridden;
    Flash flashes[kFlashSlots];std::memcpy(flashes,Current().flashes,sizeof(flashes));const int flashNext=Current().flashNext;
    for(auto& f:flashes)f.model=nullptr;   // freeze detached effects; their destructor releases the borrowed matrix
    Current()=State{};Current().cam=cam;Current().cameraApplied=applied;Current().key=key;Current().overridden=overridden;
    ClearViews(static_cast<int>(selected-states));
    std::memcpy(Current().flashes,flashes,sizeof(flashes));Current().flashNext=flashNext;
}

// The weapon in `hand` (nullptr: none) and whether it hangs on a flipped mount (armsFlip_*: the Fencer's shields).
const unsigned char* HandWeapon(int hand,bool* flip) noexcept {
    *flip=false;
    for(int i=0;i<Current().inHandCount;++i) {
        if(Current().handOf[i]!=hand)continue;
        const unsigned char* w=static_cast<const unsigned char*>(Current().inHand[i])-kWeaponModel;
        const auto mount=At<const unsigned char*>(w,kWeaponMount);
        const auto name=mount ? At<const wchar_t*>(mount,0) : nullptr;
        *flip=name && std::wcsncmp(name,L"armsFlip",8)==0;
        return w;
    }
    return nullptr;
}

bool NativeGrip(const unsigned char* weapon) noexcept {
    if(!weapon || !image)return false;
    // Read the class contract, not a per-weapon model/row exception. All pointers and descriptor RVAs must belong
    // to the already verified native image. Unknown/custom classes keep the existing firearm placement.
    const auto vt=At<const unsigned char*>(weapon,0);
    const auto base=reinterpret_cast<std::uintptr_t>(image),end=base+edf::kImageSize;
    const auto v=reinterpret_cast<std::uintptr_t>(vt);
    if(v<base+8 || v>end-8)return false;
    const auto locator=At<const unsigned char*>(vt-8,0);
    const auto col=reinterpret_cast<std::uintptr_t>(locator);
    if(col<base || col>end-0x10)return false;
    const auto td=At<std::uint32_t>(locator,0xC);
    if(td>=edf::kImageSize-0x50)return false;
    const char* name=reinterpret_cast<const char*>(image+td+0x10);
    return std::strcmp(name,".?AVWeapon_Swing@@")==0 || std::strcmp(name,".?AVWeapon_ImpactHammer@@")==0 ||
           std::strcmp(name,".?AVWeapon_PileBanker@@")==0 || std::strcmp(name,".?AVWeapon_Shield@@")==0;
}

// The weapon `w`'s size along its own axes (fp_view.h FrameBounds, docs/re/fp-render-re.md §17): its model's skeleton
// instance (model+0xA0, the one whose +0x70 is the Umbra box model+0x110) keeps each bone's box in its bone record
// (flag +0x09, half sizes +0xF0, centre +0x100, the world matrix +0xB0: the records 0x11005E0 reads); measured in
// bone 0's frame (the weapon's root). False: no bone with a box.
bool WeaponBounds(const unsigned char* w,M4* out) noexcept {
    constexpr std::size_t kInst=0xA0,kBoxFlag=0x09,kBoxHalf=0xF0,kBoxCentre=0x100;
    constexpr int kMostBoxes=64;
    const unsigned char* inst=w+kWeaponModel+kInst;
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    const auto n=At<std::int32_t>(inst,kInstCount);
    if(!bones || n<=0 || n>kMostBones)return false;
    fpview::BoneBox boxes[kMostBoxes];
    int count=0;
    for(std::int32_t i=0;i<n && count<kMostBoxes;++i) {
        const unsigned char* rec=bones+static_cast<std::size_t>(i)*kBoneStride;
        if(!rec[kBoxFlag])continue;
        fpview::BoneBox& b=boxes[count++];
        b.world=MatrixAt(rec+kBoneWorld);
        std::memcpy(b.half,rec+kBoxHalf,12);std::memcpy(b.centre,rec+kBoxCentre,12);
    }
    return fpview::FrameBounds(MatrixAt(bones+kBoneWorld),boxes,count,out);
}

// The size of the weapon in `hand` (cached a weapon: WeaponBounds), false: none.
bool HandBounds(int hand,const unsigned char* w,M4* out) noexcept {
    if(!w)return false;
    if(Current().boundsOf[hand]!=w) {
        Current().boundsOf[hand]=w;
        Current().boundsOk[hand]=WeaponBounds(w,&Current().bounds[hand]);
        if(Cfg().debug) {
            float half[3]{},native[3]{};
            fpview::HalfSizes(Current().bounds[hand],half);
            const M4 box=MatrixAt(w+kWeaponModel+kModelBounds);
            fpview::HalfSizes(box,native);
            Log("FP weapon %p size along its own axes %.2f x %.2f x %.2f (ok %d); its Umbra box %.2f x %.2f x %.2f, off-diagonal %.3f",
                static_cast<const void*>(w),half[0],half[1],half[2],Current().boundsOk[hand],native[0],native[1],native[2],
                std::fabs(box.m[1])+std::fabs(box.m[2])+std::fabs(box.m[4])+std::fabs(box.m[6])+std::fabs(box.m[8])+std::fabs(box.m[9]));
        }
    }
    if(Current().boundsOk[hand])*out=Current().bounds[hand];
    return Current().boundsOk[hand];
}

// A short, upright handheld controller has no fore-end. In particular the Air Raider's handset
// measures 0.05 x 0.16 x 0.05 m (half extents). Pulling the opposite wrist to its little box
// put an open palm across its display. Use the model's own axes, independent of camera pitch.
bool Handheld(const M4& box) noexcept {
    float half[3];fpview::HalfSizes(box,half);
    return half[1]>0.0f && half[1]<=0.25f && half[0]<=0.12f && half[2]<=0.12f &&
           half[1]>=1.5f*std::fmax(half[0],half[2]);
}

// A bulky or long weapon held further off (measured half sizes right x up x ahead: the Air Raider's limpet gun
// 0.28 x 0.17 x 0.46 filled half the view at the rifle's grip; the Mag Blaster 0.03 x 0.12 x 0.50 did not), a shield
// out to the side (fp_view.h FitGrip). The size is the weapon's along its own axes (WeaponBounds), never the Umbra box
// model+0x110: that one is along the world's axes, so the hold moved with the way the player faced (the user,
// 2026-10-18: centred facing east or west, off to the right with the arms showing facing north or south) and with the
// walk's sway (the twitch). `grip` in the camera's frame (x to the left); `dual`: both hands hold one (their grips are
// already set for the Fencer's big weapons: only a shield is moved).
void Fit(int hand,bool dual,float* grip) noexcept {
    bool flip=false;
    const unsigned char* w=HandWeapon(hand,&flip);
    M4 box;
    if(!HandBounds(hand,w,&box))return;
    float half[3];
    fpview::HalfSizes(box,half);
    if(!dual && !flip && Handheld(box) && !NativeGrip(w)) {
        // Keep the centre of a short prop above the lower edge even if its mount is at the top.
        grip[1]=std::fmax(grip[1],-0.28f*grip[2]-box.m[13]);
        return;
    }
    fpview::FitGrip(half,dual,flip,hand==kRight ? -1.0f : 1.0f,grip);   // away from the middle, in the camera's x
}

// Each hand's T from the poses as they are now (above: its own weapon's anchor, else the other hand's T, else the aim
// frame), with the hold the camera step chose (Current().grip, .hold, .moved, .nativeRest). A firearm's T anchors on
// `frame` (its root, or around a shot the rest before it: ShotAnchor); everything placed through T reads `anchor`, the
// root as drawn, so the kick shows.
void BuildViews(const unsigned char* h,const unsigned char* cam,const M4* anchor,const M4* frame,const bool* anchored) noexcept {
    const Config& c=Cfg();
    const M4 view=MatrixAt(cam+kCamMatrix);
    if(Current().nativeArms) {
        // A stock action (fp_aim.h NativeArms): both arms where its animation puts them, seen from the eye. No grip, no
        // scale, no motion, no IK: the hold and the arm fit are for a weapon in hand, and posed onto a gesture they
        // fought it (the hands' jitter, test site #32).
        for(int hand=kRight;hand<=kLeft;++hand) {
            Current().view[hand]=fpview::Identity();Current().viewOk[hand]=true;Current().shown[hand]=true;
            Current().onOther[hand]=false;Current().axisOk[hand]=false;
        }
        Current().built=view;Current().builtReady=true;
        for(int hand=kRight;hand<=kLeft;++hand){Current().probeAnchor[hand]=anchor[hand];Current().probeAnchored[hand]=anchored[hand];}
        return;
    }
    for(int hand=kRight;hand<=kLeft;++hand) {
        bool flip=false;
        const auto weapon=HandWeapon(hand,&flip);
        const bool native=Current().nativeWeapon[hand]!=nullptr && Current().nativeWeapon[hand]==weapon;
        Current().viewOk[hand]=anchored[hand] && (native
            ? fpview::NativeGripTransform(anchor[hand],MatrixAt(h+kAim),view,Current().grip[hand],c.fpScale,&Current().view[hand],Current().moved[hand],Current().nativeRest[hand])
            : fpview::AnchoredTransform(frame[hand],view,Current().grip[hand],c.fpScale,&Current().view[hand],Current().moved[hand]));
        Current().axisOk[hand]=Current().viewOk[hand];
        if(Current().axisOk[hand])fpview::Point(Current().view[hand],anchor[hand].m+12,Current().axis[hand]);
    }
    for(int hand=kRight;hand<=kLeft;++hand) {
        const int other=1-hand;
        Current().shown[hand]=true;
        Current().onOther[hand]=false;
        if(Current().viewOk[hand])continue;
        if(Current().viewOk[other]) {
            Current().view[hand]=Current().view[other];Current().viewOk[hand]=true;
            // Keep the native support-hand/reload animation; proximity is not a visibility switch. The hand is held to
            // the other weapon's box along its own axes, placed by its root as drawn (anchor) and moved through its T.
            bool flip=false;
            const auto weapon=HandWeapon(other,&flip);
            M4 box;
            Current().onOther[hand]=HandBounds(other,weapon,&box);
            if(Current().onOther[hand] && !flip && !Current().nativeWeapon[other] && Handheld(box) && !Current().reloadLeft) {
                // Hide the idle limb through the existing per-arm skin mask. A reload or stock
                // gesture owns both hands and gets them back without any controller-specific pose.
                Current().shown[hand]=false;
                Current().onOther[hand]=false;
            }
            if(Current().onOther[hand])Current().otherBox[hand]=fpview::Mul(fpview::Mul(box,anchor[other]),Current().view[other]);
            Current().axisOk[hand]=true;
            for(int i=0;i<3;++i)Current().axis[hand][i]=Current().axis[other][i];
            continue;
        }
        Current().viewOk[hand]=fpview::ViewTransform(MatrixAt(h+kAim),view,Current().hold,c.fpScale,&Current().view[hand],Current().moved[kRight]);
    }
    Current().built=view;Current().builtReady=true;
    for(int hand=kRight;hand<=kLeft;++hand){Current().probeAnchor[hand]=anchor[hand];Current().probeAnchored[hand]=anchored[hand];}
}

// The camera step's placement of each hand's anchors in the camera's frame (L = anchor * T * C^-1): where the draw
// must show them whatever the poses have become by then.
void Placements(const M4* anchor,const bool* anchored,const M4& camera) noexcept {
    M4 inv;
    const bool invOk=fpview::InverseAffine(camera,&inv);
    const auto inst=Current().body ? At<const unsigned char*>(Current().body,kBaseLod+kLodInst) : nullptr;
    const auto pose=inst ? At<const float*>(inst,kInstPose) : nullptr;
    for(int hand=kRight;hand<=kLeft;++hand) {
        Current().placeWeaponOk[hand]=invOk && anchored[hand] && Current().viewOk[hand];
        if(Current().placeWeaponOk[hand])Current().placeWeapon[hand]=fpview::Mul(fpview::Mul(anchor[hand],Current().view[hand]),inv);
        // The body's anchor: the bone its hand's weapon hangs on (the other hand's for a free hand on it), else the
        // hand's own mount bone. Natively the weapon's root is that bone's matrix (§8; measured equal at the step).
        bool flip=false;
        const unsigned char* w=anchored[hand] ? HandWeapon(hand,&flip) : Current().onOther[hand] ? HandWeapon(1-hand,&flip) : nullptr;
        const auto mount=w ? At<const unsigned char*>(w,kWeaponMount) : nullptr;
        const wchar_t* name=mount ? At<const wchar_t*>(mount,0) : nullptr;
        if(!name)name=hand==kRight ? L"arms_r" : L"arms_l";
        wcsncpy_s(Current().bodyMount[hand],name,_TRUNCATE);
        const int at=pose ? BoneIndex(inst,Current().bodyMount[hand]) : -1;
        Current().placeBodyOk[hand]=invOk && at>=0 && Current().viewOk[hand];
        if(Current().placeBodyOk[hand])
            Current().placeBody[hand]=fpview::Mul(fpview::Mul(MatrixAt(reinterpret_cast<const unsigned char*>(pose+at*16)),Current().view[hand]),inv);
        // The soldier's own shoulder (the upper arm's head, jowan0) seen from the eye, shrunk with the viewmodel: where
        // a support arm's upper arm points (§17.4: 0.2 m out, 0.17 m behind the eye for the Ranger; the kata clavicle
        // spacing the chain uses is 0.084 m).
        const int head=pose ? BoneIndex(inst,hand==kRight ? L"jowan0_r" : L"jowan0_l") : -1;
        Current().shoulderOk[hand]=invOk && head>=0;
        if(Current().shoulderOk[hand]) {
            fpview::Point(inv,pose+head*16+12,Current().shoulder[hand]);
            for(float& v:Current().shoulder[hand])v*=Cfg().fpScale;
        }
    }
}

// No kick carries over a ride: the rest R0 before boarding, rounds told and the count seen are dropped both ways.
void ForgetKicks() noexcept {
    for(int hand=kRight;hand<=kLeft;++hand) {
        Current().shotHold[hand]=fpview::ShotHold{};Current().shotWeapon[hand]=nullptr;
        Current().shotsTold[hand]=0;Current().shotCount[hand]=0;
    }
}

// Each hand's firearm anchor this step (fp_view.h ShotAnchor): its root, or around a shot the rest before it. A shot is
// what FirstPersonShot told (0x696FD0, every round) or the weapon's own count rising; the hold runs its window and on
// through the weapon's after-shot phase (+0xBD4 2), a reload does not cut it (fp_view.h); a melee weapon or shield (NativeGrip) keeps its own placement.
void Kicks(const unsigned char* h,const M4* anchor,const bool* anchored,M4* frame) noexcept {
    const M4 aim=MatrixAt(h+kAim);
    for(int hand=kRight;hand<=kLeft;++hand) {
        bool flip=false;
        const unsigned char* w=HandWeapon(hand,&flip);
        auto& s=Current().shotHold[hand];
        const std::int32_t count=w ? At<std::int32_t>(w,kShotCount) : 0;
        if(w!=Current().shotWeapon[hand]) {
            s=fpview::ShotHold{};Current().shotWeapon[hand]=w;Current().shotsTold[hand]=0;Current().shotCount[hand]=count;
        }
        const std::int32_t counted=count-Current().shotCount[hand];
        const bool shot=Current().shotsTold[hand]>0 || (counted>0 && counted<10);
        Current().shotsTold[hand]=0;Current().shotCount[hand]=count;
        if(!w || !anchored[hand] || NativeGrip(w)){s=fpview::ShotHold{};continue;}
        const bool was=s.holding;
        const std::int32_t state=At<std::int32_t>(w,kFireState);
        const bool moved=fpview::ShotAnchor(s,anchor[hand],aim,shot,state==2,&frame[hand]);
        if(!Cfg().debug || !(moved || was))continue;
        // Debug=1 (the kick's probe): the root's departure from its rest R0 in the aim frame, each step of the hold.
        const M4& l=s.last;const M4& r=s.rest;
        const float d[3]={l.m[12]-r.m[12],l.m[13]-r.m[13],l.m[14]-r.m[14]};
        float trace=0.0f;
        for(int i=0;i<3;++i)trace+=l.m[i*4]*r.m[i*4]+l.m[i*4+1]*r.m[i*4+1]+l.m[i*4+2]*r.m[i*4+2];
        const float turn=std::acos(fpview::Clamp(0.5f*(trace-1.0f),-1.0f,1.0f))*57.29578f;
        const float up=std::atan2(l.m[9],l.m[10])-std::atan2(r.m[9],r.m[10]);
        Log("FP kick %s %p: %s %d, root from rest (%.3f,%.3f,%.3f) m (aim frame: right, up, ahead), turned %.2f deg (bore up %.2f), shot %d, fire state %d",
            hand==kRight ? "right" : "left",static_cast<const void*>(w),s.holding ? "hold" : "ease",s.holding ? s.frames : s.blend,
            d[0],d[1],d[2],turn,up*57.29578f,shot,state);
    }
}

// The camera step: which weapons, the hold (grip, fitted; the motion's springs a step), each hand's T.
void Views(const unsigned char* h,const unsigned char* cam) noexcept {
    const Config& c=Cfg();
    M4 anchor[2]={fpview::Identity(),fpview::Identity()};
    bool anchored[2];
    Hands(h,anchor,anchored);
    const bool both=anchored[kRight] && anchored[kLeft];
    const float gx=fpview::CenteredGrip(both ? c.fpDualGripX : c.fpGripX,c.fpCenter),gy=both ? c.fpDualGripY : c.fpGripY,gz=both ? c.fpDualGripZ : c.fpGripZ;
    float grip[2][3]={{-gx,gy,gz},{gx,gy,gz}};   // right is -x
    if(c.fpFit)for(int hand=kRight;hand<=kLeft;++hand)Fit(hand,both,grip[hand]);
    std::memcpy(Current().grip,grip,sizeof(grip));
    Current().hold[0]=-c.fpHoldX;Current().hold[1]=c.fpHoldY;Current().hold[2]=c.fpHoldZ;
    const float pivots[2][3]={{anchored[kRight] ? grip[kRight][0] : kPivot[0],anchored[kRight] ? gy : kPivot[1],anchored[kRight] ? gz : kPivot[2]},
                              {anchored[kLeft] ? grip[kLeft][0] : -kPivot[0],anchored[kLeft] ? gy : kPivot[1],anchored[kLeft] ? gz : kPivot[2]}};
    if(c.fpMotion)Motion(h,pivots);
    else Current().moved[kRight]=Current().moved[kLeft]=fpview::Identity();
    for(int hand=kRight;hand<=kLeft;++hand) {
        bool flip=false;
        const auto weapon=HandWeapon(hand,&flip);
        const bool native=NativeGrip(weapon);
        if(native && anchored[hand] && Current().nativeWeapon[hand]!=weapon) {
            M4 inverse;
            if(fpview::InverseAffine(MatrixAt(h+kAim),&inverse)) {
                fpview::Point(inverse,anchor[hand].m+12,Current().nativeRest[hand]);
                Current().nativeWeapon[hand]=weapon;
            }
        }
        if(!native)Current().nativeWeapon[hand]=nullptr;
    }
    M4 frame[2]={anchor[kRight],anchor[kLeft]};
    Kicks(h,anchor,anchored,frame);
    BuildViews(h,cam,anchor,frame,anchored);
    Placements(anchor,anchored,MatrixAt(cam+kCamMatrix));
    if(c.debug){Current().probeCamThread=GetCurrentThreadId();++Current().probeCamSteps;}
    Probe(anchored,anchor,MatrixAt(cam+kCamMatrix));
}

// Debug=1 with the view stock: the weapon in hand's draws counted as well (the same counters), to compare.
std::atomic<const void*> watched{nullptr};   // read by the draws (render thread)
void Watch(const unsigned char* h) noexcept {
    const unsigned char* w=Cfg().debug && h ? SetWeapon(h,0) : nullptr;
    watched.store(w ? w+kWeaponModel : nullptr,std::memory_order_relaxed);
}

// The soldier this camera follows (+0x360, the SoldierBase cast of its target: null for a vehicle) when it is this
// machine's player (measured: PlayerHuman, fed by the board prompt's walk and stale after 2 s, dropped the view out
// of first person mid-mission with no vehicle near).
// In a vehicle (camera step, after the stock one): the eye at the seat's cockpit (fp_vehicle.cpp), the rider not drawn:
// both hands' T the identity and neither arm shown, so its colour index list is empty. The native model draw still
// runs (its secondary physics keep running, fp-render-re.md §3), and its shadow stays.
// The game puts the rider's own weapons away; the near clip and the look smoothing are the stock ones in a vehicle.
// False: no eye (no cockpit in this seat: the stock camera then).
// The seat's sticks as the rider holds them (the seat block a player's HumanBase writes, docs/re/heli-input-re.md §4:
// +0x2C0 / +0x2C4 the left stick, +0x2D0 / +0x2D4 the right, each -1..1), followed for the seat's control sticks.
void FollowSticks(const RideView& ride) noexcept {
    constexpr std::size_t kSeatSticks[4]={0x2C0,0x2C4,0x2D0,0x2D4};
    State& s=Current();
    const ULONGLONG now=GameMs();
    const float dt=s.stickAt && now>s.stickAt ? static_cast<float>(now-s.stickAt)*0.001f : 0.0f;
    s.stickAt=now ? now : 1;
    const unsigned char* seat=ride.seat>=0 && static_cast<unsigned>(ride.seat)<SeatCount(ride.vehicle) ?
                              SeatAt(ride.vehicle,static_cast<unsigned>(ride.seat)) : nullptr;
    const bool read=seat && Readable(seat+0x2C0,0x18);
    float want[4]{};
    for(int i=0;i<4;++i) {
        want[i]=read ? fpview::Clamp(At<float>(seat,kSeatSticks[i]),-1.0f,1.0f) : 0.0f;
        s.stick[i]=instruments::StickFollow(s.stick[i],want[i],dt);
    }
    static ULONGLONG logged=0;
    if(Cfg().debug && now-logged>=500 && (want[0]!=0.0f || want[1]!=0.0f || want[2]!=0.0f || want[3]!=0.0f)) {
        logged=now;
        Log("FP sticks seat %d: left %.2f %.2f, right %.2f %.2f",ride.seat,want[0],want[1],want[2],want[3]);
    }
}

bool Ride(unsigned char* cam,unsigned char* h) noexcept {
    float eye[3];
    RideView ride{};
    if(!VehicleEye(h,eye,&ride))return false;
    // Boarding ends the on-foot viewmodel. Refresh ownership before returning its batches:
    // a weapon may have been removed since the last camera step. Do this before Ride drops
    // the weapon lists, otherwise StillPlayers cannot return even a surviving weapon's batch.
    Gather(h);
    Rebatch(true);
    if(!Current().riding || Current().ride.vehicle!=ride.vehicle || Current().ride.seat!=ride.seat ||
       Current().rideCtrl!=At<const void*>(ride.vehicle,kSelfCtrl)) {
        Current().instrumentsReady=false;
        Current().seatMotion={};
        // A panoramic cockpit boots on the vehicle's first start only: nobody (no NPC, no other machine's player, not
        // this one before) has been aboard it this mission (crew.cpp VehiclePowered).
        Current().bootAt=0;
        std::memset(Current().stick,0,sizeof(Current().stick));Current().stickAt=0;
        if(ride.panoramic && !VehiclePowered(ride.vehicle)) {
            const ULONGLONG now=GameMs();
            Current().bootAt=now ? now : 1;
            Log("FP panoramic cockpit boots: %p seat %d",static_cast<void*>(ride.vehicle),ride.seat);
        }
        if(ride.panoramic)PowerVehicle(ride.vehicle);
        Current().have=false;Current().reloadLeft=0;Current().motion=fpmotion::State{};
        for(auto& event:Current().shotEvent)event=State::ShotEvent{};
        ForgetKicks();
        Log("FP in a vehicle: %s %p seat %d, eye at its cockpit (%.2f %.2f %.2f)",ride.name ? ride.name : "?",
            static_cast<void*>(ride.vehicle),ride.seat,eye[0],eye[1],eye[2]);
    }
    Current().riding=true;Current().ride=ride;Current().rideCtrl=At<const void*>(ride.vehicle,kSelfCtrl);
    FollowSticks(ride);
    HookDrawOf(At<void**>(ride.vehicle+0xE40,0));
    // Most seats follow their physical cockpit frame. Sazabi's decorated neck is not its pilot's view controller:
    // preserve the physical eye while taking rotation from the same heading/pitch that drives its aim.
    // A stock helicopter the mouse flies likewise looks along the mouse's view (heli.cpp), not its airframe's bone.
    if(!SazabiFirstPersonFrame(ride.vehicle,static_cast<unsigned>(ride.seat),ride.frame))
        PlayerHeliFirstPersonFrame(ride.vehicle,static_cast<unsigned>(ride.seat),ride.frame);
    VehicleScreens(ride.vehicle,ride.seat,eye,&Current().screens);
    // A weapon station's camera is on its gun, every gunner seat alike, and an open seat's eye (its gaze marker: the
    // M163's operator at his gun) looks where its gun does (fp_view.h GunCameraFrame / GunCameraWay): from the marker's
    // eye along the gun's bore where the gun turns (vhud.cpp SeatGunLine: its elevation stops are the view's), else a
    // station along the stock seat camera's way (cam+0x220 as the native step left it: a rider's virtual aim), an open
    // seat along its bone. Cockpit seats keep their frame as above (the bone's, or the Sazabi / mouse-flown heli view).
    bool sensor=false;
    for(int i=0;i<Current().screens.n;++i)sensor=sensor || Current().screens.s[i].kind==ScreenKind::sensor;
    const void* const rv=ride.vehicle;
    const bool flies=PlayerJetCraft(rv) || IsHelicopter(rv) || IsSazabi(rv);
    float way[3]={0,0,0};
    const bool bore=fpview::GunCameraSeat(sensor,ride.gaze,flies,ride.seat) && SeatGunLine(rv,static_cast<unsigned>(ride.seat),way);
    const fpview::GunWay along=fpview::GunCameraWay(sensor,ride.gaze,flies,ride.seat,bore);
    if(along==fpview::GunWay::stock)std::memcpy(way,cam+kCamMatrix+32,12);
    M4 gunCam;
    const bool gunCamera=along!=fpview::GunWay::cockpit && fpview::GunCameraFrame(way,eye,&gunCam);
    if(gunCamera!=Current().gunCamera){Current().gunCamera=gunCamera;Log("FP seat %d: %s",ride.seat,gunCamera ? "a gun camera, laid with the aim" : "its cockpit's frame");}
    std::memcpy(cam+kCamMatrix,gunCamera ? gunCam.m : ride.frame,64);
    // Move only the eye. The turret sight, free-look axes and actual seat stay
    // authoritative. Rebase the instruments so their projected corners remain
    // attached to the physical dashboard rather than sliding with the eye.
    auto& suspension=Current().seatMotion;
    const float travel=ride.seat==0 && !flies && !gunCamera && !sensor && !ride.gaze ?
        ride_motion::Travel(ride.name) : 0.0f;
    if(travel>0) {
        suspension.Step(reinterpret_cast<const float*>(ride.vehicle+kMatrix),eye,GameMs(),travel);
        auto* position=reinterpret_cast<float*>(cam+kCamMatrix)+12;
        for(int k=0;k<3;++k) {
            position[k]+=suspension.correction[k];
            for(int i=0;i<Current().screens.n;++i)Current().screens.s[i].off[k]-=suspension.correction[k];
        }
    } else suspension={};
    VehicleLookCamera(h,reinterpret_cast<float*>(cam+kCamMatrix));
    std::memcpy(Current().screens.frame,Current().ride.frame,64);
    std::memcpy(Current().screens.camera,cam+kCamMatrix,64);
    Current().screens.panoramic=ride.panoramic;
    const ULONGLONG now=GameMs(),start=Current().bootAt;
    Current().screens.boot=start ? (now>start ? static_cast<float>(now-start)*0.001f : 0.0f) : instruments::kBootEnd+1.0f;
    Current().screens.phase=static_cast<float>(now%2400u)/2400.0f;
    ReturnNear(cam);
    if(Current().smoothSet){Put<float>(h,kLookSmooth,Current().savedSmooth);Current().smoothSet=false;}
    Current().body=h+kBodyModel;Current().weaponCount=0;Current().inHandCount=0;
    for(int hand=kRight;hand<=kLeft;++hand) {
        Current().view[hand]=fpview::Identity();Current().viewOk[hand]=true;Current().shown[hand]=false;Current().axisOk[hand]=false;Current().onOther[hand]=false;
    }
    return true;
}

unsigned char* CameraPlayer(const unsigned char* cam) noexcept {
    auto h=At<unsigned char*>(cam,kCamTarget);
    return h && IsSoldier(h) && edf::IsPlayer(h) ? h : nullptr;
}

void Camera(unsigned char* cam) noexcept {
    const Config& c=Cfg();
    unsigned char* const h=CameraPlayer(cam);
    Toggle(h);
    if(!Wanted(cam,h)){if(Current().on && Current().cam==cam)Leave();if(!Current().on)Watch(h);return;}
    watched.store(nullptr,std::memory_order_relaxed);
    if(!Current().on || Current().cam!=cam || Current().human!=h || Current().bodyCtrl!=At<const void*>(h,kSelfCtrl)) {
        Leave();
        FrameRateCameraCut(cam);
        Current().on=true;Current().cam=cam;Current().human=h;Current().fresh=true;Current().moved[kRight]=Current().moved[kLeft]=fpview::Identity();
        Log("FP view on %p (player %p)",cam,h);
    }
    Current().aimOk=false;
    if(!HumanOnFoot(h)) {
        if(!Ride(cam,h))Leave();
        return;
    }
    if(Current().riding){Current().riding=false;Current().fresh=true;ForgetKicks();Log("FP on foot again");}
    const unsigned char* head=BoneNamed(h+kBodyInst,L"head");
    const M4 body=MatrixAt(h+kBodyFrame);
    float headAt[3];
    if(head)std::memcpy(headAt,head+kBoneWorld+48,12);
    else {const float up[3]={0.0f,1.7f,0.0f};fpview::EyeWorld(body,up,headAt);}
    fpview::EaseEye(body,headAt,c.fpEyeUp,c.fpEyeAhead,c.fpViewHeightEase,Current().fresh,Current().eyeLocal);
    Current().fresh=false;
    float eye[3];
    fpview::EyeWorld(body,Current().eyeLocal,eye);
    std::memcpy(cam+kCamEyeRow,eye,12);
    // The aim this step leaves (fp_aim.h Converge): the native view's forward row, the soldier's aim frame (camera
    // state 1 0xFB520: the eye and the look-at differ in z only, so its rows are the aim frame's +0x60 rows).
    std::memcpy(Current().aimCamDir,cam+kCamMatrix+32,12);
    Current().aimOk=fpaim::Unit3(Current().aimCamDir);Current().aimHitHave=false;
    Current().stepNearSet=false;
    const bool depthReady=ViewDepthReady();
    if(!depthReady)ReturnNear(cam);
    if(depthReady && c.fpNear>0.0f && !Current().overridden){
        Current().stepNear=At<float>(cam,kCamNear);Current().stepNearSet=true;
        Current().nearSet=true;
        ViewWriteNear(cam,c.fpNear);Current().writtenNear=c.fpNear;
    }
    if(c.fpAimSnap){if(!Current().smoothSet){Current().savedSmooth=At<float>(h,kLookSmooth);Current().smoothSet=true;}Put<float>(h,kLookSmooth,1.0f);}
    Gather(h);
    Views(h,cam);
    Rebatch(Current().overridden);
    if(!Current().overridden)Unbatch();
    Flashes();
}

// The render about to start: the viewmodel's models placed around the eye for Umbra (above). The first person's turn
// of render_record.cpp, after the frame rate's poses (it places from the eye drawn this frame).
void RenderStart() noexcept {
    SyncSession();++renderFrame;
}

// The recording's first projection (render_record.cpp): the viewmodel's Umbra boxes around the eye this frame draws.
// Not before the recording: its loop (0x1197950 -> 0x6C06A0) places every soldier's model again from its own bounds,
// the body's and the weapons' too, on every frame (M001, 2026-11-24).
void FirstProjection(void*,const int*,bool first) noexcept {
    if(!first)return;
    State* before=selected;
    __try { for(auto& state:states)if(state.on && !state.overridden){selected=&state;PlaceAll(false);} } __except(EXCEPTION_EXECUTE_HANDLER){}
    selected=before;
}

// A model of the viewmodel drawn in the selected view's opaque pass in progress (render thread: counted by that pass's
// own ends, not by the game thread's renders, which run up to three steps ahead of the draws).
void Drew1(const void* model) noexcept {
    DrawOwn& o=Own();
    Drawn1* free=nullptr;
    for(Drawn1& d:o.drawn1) {
        if(d.model==model){d.frame=o.pass1;return;}
        if(!free && d.frame!=o.pass1)free=&d;
    }
    if(free)*free=Drawn1{model,o.pass1};
}

bool Drew1Now(const void* model) noexcept {
    const DrawOwn& o=Own();
    for(const Drawn1& d:o.drawn1)if(d.model==model && d.frame==o.pass1)return true;
    return false;
}

// The opaque pass's end: what of the viewmodel it left out, submitted.
void PassEndSelected(void* system,int pass) {
    __try {
        const DrawSnap& d=Snap();
        if(d.on && pass==1) {
            const void* models[kMostSets+1];
            int n=0;
            if(ModelOwnerIs(d.body,kBodyModel,d.bodyCtrl))models[n++]=d.body;
            for(int i=0;i<d.inHandCount && n<kMostSets+1;++i)
                if(ModelOwnerIs(d.inHand[i],kWeaponModel,d.inHandCtrls[i]))models[n++]=d.inHand[i];
            for(int i=0;i<n;++i)
                if(models[i] && At<const void*>(models[i],kUmbraObject) && !Drew1Now(models[i]))
                    reinterpret_cast<SubmitFn>(image+kSubmit)(system,const_cast<void*>(models[i]),1);
        }
        if(pass==1)++Own().pass1;   // the pass ends: the next starts with none drawn
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    reinterpret_cast<PassEndFn>(image+kPassEnd)(system,pass);
}

void __fastcall PassEndHook(void* system,int pass) {
    mesh12::EndOpaque(); // before the optional viewmodel and the queued stock draws
    State* state=ViewState(static_cast<unsigned char*>(system)+0xE0);
    if(!state){reinterpret_cast<PassEndFn>(image+kPassEnd)(system,pass);return;}
    StateScope scope(state);
    DrawSnap snap;
    if(!TakeSnapshot(&snap)){reinterpret_cast<PassEndFn>(image+kPassEnd)(system,pass);return;}
    SnapScope taken(&snap);PassEndSelected(system,pass);
}

// The camera step's state as the draws are to read it (game thread).
void Publish() noexcept {
    Published& p=published[selected-states];
    const State& c=Current();
    p.snap.Publish([&](DrawSnap& d){
        d.on=c.on && !c.overridden;d.riding=c.riding;d.body=c.body;d.bodyCtrl=c.bodyCtrl;d.rideCtrl=c.rideCtrl;
        d.rideModel=c.riding && c.ride.vehicle ? c.ride.vehicle+0xE40 : nullptr;
        std::memcpy(d.weapons,c.weapons,sizeof(d.weapons));std::memcpy(d.weaponCtrls,c.weaponCtrls,sizeof(d.weaponCtrls));d.weaponCount=c.weaponCount;
        std::memcpy(d.inHand,c.inHand,sizeof(d.inHand));std::memcpy(d.inHandCtrls,c.inHandCtrls,sizeof(d.inHandCtrls));
        std::memcpy(d.handOf,c.handOf,sizeof(d.handOf));d.inHandCount=c.inHandCount;
        for(int k=0;k<2;++k) {
            d.viewOk[k]=c.viewOk[k];d.shown[k]=c.shown[k];d.onOther[k]=c.onOther[k];
            d.placeWeaponOk[k]=c.placeWeaponOk[k];d.placeBodyOk[k]=c.placeBodyOk[k];d.shoulderOk[k]=c.shoulderOk[k];
            d.view[k]=c.view[k];d.otherBox[k]=c.otherBox[k];d.placeWeapon[k]=c.placeWeapon[k];d.placeBody[k]=c.placeBody[k];
            d.boundsOk[k]=c.boundsOk[k];d.bounds[k]=c.bounds[k];
            std::memcpy(d.bodyMount[k],c.bodyMount[k],sizeof(d.bodyMount[k]));std::memcpy(d.shoulder[k],c.shoulder[k],12);
        }
        d.reloadLeft=c.reloadLeft;
        d.hasCam=c.cam!=nullptr;d.camera=c.builtReady ? c.built : fpview::Identity();
        if(c.riding)std::memcpy(d.camera.m,c.screens.camera,64);
        d.rideSeat=c.ride.seat;d.instrumentsReady=c.instrumentsReady;d.instruments=c.instruments;
        d.panoramic=c.riding && c.ride.panoramic;
        d.seatInViewOk=false;
        if(c.riding && c.screens.physical) {
            M4 eye,inverse;
            std::memcpy(eye.m,c.screens.frame,64);
            if(fpview::InverseAffine(d.camera,&inverse)) {
                d.seatInView=fpview::Mul(eye,inverse);
                d.seatInViewOk=fpview::Finite(d.seatInView);
            }
        }
        d.boot=d.panoramic ? c.screens.boot : instruments::kBootEnd+1.0f;
        std::memcpy(d.stick,c.stick,sizeof(d.stick));
        for(int k=0;k<2;++k){d.probeAnchor[k]=c.probeAnchor[k];d.probeAnchored[k]=c.probeAnchored[k];}
        d.nativeArms=c.nativeArms && !c.riding;
    });
}

// Whether the last camera step drew a controlled enemy's view (its take and its give-back are cuts for the frame rate's
// interpolation, frame_rate_view.h).
bool enemyViewLast=false;

void CameraAfterNative(unsigned char* cam) noexcept {
    const M4 native=MatrixAt(cam+kCamMatrix);
    __try {
        const auto human=CameraPlayer(cam);
        const float* wasEye=native.m+12;
        const float wasLook[3]={wasEye[0]+native.m[8]*100.0f,wasEye[1]+native.m[9]*100.0f,wasEye[2]+native.m[10]*100.0f};
        float enemyEye[3],enemyLook[3];M4 controlled;
        if(human && EnemyControlCamera(human,wasEye,wasLook,enemyEye,enemyLook) && fpview::LookFrame(enemyEye,enemyLook,&controlled)) {
            // A controlled enemy owns this source player's view. Retire human viewmodel/near/batches and cancel any
            // interrupted FP-key gesture. The map/TV chain still runs outside this step and has final precedence.
            CancelToggle(human);if(Current().on)Leave();
            if(!enemyViewLast)FrameRateCameraCut(cam);
            enemyViewLast=true;
            std::memcpy(cam+kCamMatrix,controlled.m,64);
            ChaseCamUp(cam,nullptr);
        } else {
            if(enemyViewLast){enemyViewLast=false;FrameRateCameraCut(cam);}
            Camera(cam);
            if(!Current().on || Current().cam!=cam || !Current().riding) {
                VehicleLookCamera(CameraPlayer(cam),reinterpret_cast<float*>(cam+kCamMatrix),true);   // third person: round the vehicle
                // The chase follower's partial bank (turretcam.cpp): the native rows have none (LookTo takes a direction);
                // turned about the forward row, so the screen's centre and the eye stay where the step put them.
                ChaseCamUp(cam,reinterpret_cast<float*>(cam+kCamMatrix));
            } else ChaseCamUp(cam,nullptr);   // first person: the cockpit bone's own frame
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER){ChaseCamUp(cam,nullptr);CancelToggle(nullptr);const auto key=Current().key;const bool overridden=Current().overridden;Current()=State{};Current().cam=cam;Current().key=key;Current().overridden=overridden;ClearViews(static_cast<int>(selected-states));}
    // One transaction for the final local view, irrespective of its owner. Rotation and eye are separate fields;
    // another layer moving only the eye must not leave our old rotation as next frame's native starting frame.
    Current().cameraApplied={cam,fpview::CameraWriteOf(native,MatrixAt(cam+kCamMatrix))};
    Publish();
}

void CamStepSelected(void* camera,void* step) {
    auto cam=static_cast<unsigned char*>(camera);
    if(Current().cameraApplied.cam==cam) {
        M4 current=MatrixAt(cam+kCamMatrix);
        fpview::ReturnCameraWrite(&current,Current().cameraApplied.edit);
        std::memcpy(cam+kCamMatrix,current.m,64);
        Current().cameraApplied=CameraApplied{};
    }
    nextCamStep(camera,step);
    CameraAfterNative(cam);
}

void SeeLocal(const State* state,unsigned char* cam) noexcept {
    if(!state)return;
    unsigned char* const human=CameraPlayer(cam);
    localSeen[state-states]=LocalSeen{human,GetTickCount64()};
    SeeCameraPlayer(human);   // PlayerHuman's source (plugin.cpp)
}
void __fastcall CamStepHook(void* camera,void* step) {
    SyncSession();
    auto cam=static_cast<unsigned char*>(camera);
    if(auto state=CameraState(camera)){StateScope scope(state);CamStepSelected(camera,step);SeeLocal(state,cam);return;}
    nextCamStep(camera,step);
    if(!CameraPlayer(cam))return; // Menu and remote cameras must not consume local player slots.
    if(auto state=AcquireCamera(camera)){StateScope scope(state);CameraAfterNative(cam);SeeLocal(state,cam);}
}

// --- The draw ---
DrawFn NextDraw(const void* model) noexcept {
    const void* vt=At<const void*>(model,0);
    for(int i=0;i<hookedCount;++i)if(hooked[i].vtable==vt)return hooked[i].next;
    return reinterpret_cast<DrawFn>(image+kModelDraw);
}

// What a drawn model is to the first person: not the player's, their body, a weapon in a hand, one put away.
enum class Part { none,body,inHand,stowed,instruments };
Part PartOf(const void* model,int* hand) noexcept {
    const DrawSnap& d=Snap();
    *hand=kRight;
    if(!d.on)return Part::none;
    if(d.riding && model==d.rideModel && ModelOwnerIs(model,0xE40,d.rideCtrl))return Part::instruments;
    if(model==d.body && ModelOwnerIs(model,kBodyModel,d.bodyCtrl))return Part::body;
    if((*hand=SnapHand(d,model))>=0)return Part::inHand;
    *hand=kRight;
    for(int i=0;i<d.weaponCount && i<kMostWeapons;++i)if(d.weapons[i]==model && ModelOwnerIs(model,kWeaponModel,d.weaponCtrls[i]))return Part::stowed;
    return Part::none;
}

// The skeleton instances a model draws with (its LODs'), each once.
int InstancesOf(unsigned char* model,unsigned char** out) noexcept {
    int n=0;
    auto add=[&](unsigned char* inst){
        if(!inst || n>=kMostInsts)return;
        for(int i=0;i<n;++i)if(out[i]==inst)return;
        out[n++]=inst;
    };
    if(Readable(model+0xA0,kInstCount+4) && At<std::int32_t>(model+0xA0,kInstCount)>0)add(model+0xA0);
    add(At<unsigned char*>(model,kBaseLod+kLodInst));
    const auto lods=At<unsigned char*>(model,kLods);
    const auto count=At<std::uint64_t>(model,kLodCount);
    if(lods && count<=8)for(std::uint64_t i=0;i<count;++i)add(At<unsigned char*>(lods+i*kLodStride,kLodInst));
    return n;
}

// --- The arms posed for the first person (fp_view.h RollAngle / TurnAbout / ReachShoulder / SegmentMap) ---
// The place the upper arm turns toward, in the eye's frame (right, up, ahead; times the viewmodel's scale): down and a
// little behind, out by half the soldier's own shoulder width (kata_l to kata_r). The way the elbow is rolled toward
// (seen along the view): out, and more down.
constexpr float kShoulderDown=-0.24f,kShoulderBack=-0.06f,kElbowOut=1.0f,kElbowDown=-1.5f;
constexpr float kSupportWristMost=0.30f;   // rad (17 deg): the support hand's wrist bent past the animation at most
constexpr float kSleeve=0.07f;   // m: the upper arm's sleeve radius (Ranger / Air Raider, rounded up)
struct ArmFit { bool ok; M4 upper,fore,hand; };   // after T: the upper arm's move, the forearm's, the hand's and fingers'

int BoneIndex(const unsigned char* inst,const wchar_t* name) noexcept {
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    const auto n=At<std::int32_t>(inst,kInstCount);
    for(std::int32_t i=0;bones && i<n && i<kMostBones;++i) {
        const auto nm=At<const wchar_t*>(bones+static_cast<std::size_t>(i)*kBoneStride,0);
        if(nm && std::wcscmp(nm,name)==0)return i;
    }
    return -1;
}

// One arm's moves (`hand` kRight / kLeft) from the instance's draw pose (`pose`, before T) and the hand's T.
ArmFit FitArm(const unsigned char* inst,const float* pose,const M4& t,int hand,const M4& camera,const fpview::Frustum& frustum,
              const M4* otherBox) noexcept {
    ArmFit fit{};
    const DrawSnap& snap=Snap();
    const wchar_t* const names[2][4]={{L"jowan0_r",L"kawan0_r",L"te_r",L"kata_r"},{L"jowan0_l",L"kawan0_l",L"te_l",L"kata_l"}};
    int at[4];
    for(int k=0;k<4;++k)if((at[k]=BoneIndex(inst,names[hand][k]))<0)return fit;
    const int otherKata=BoneIndex(inst,names[1-hand][3]);
    if(otherKata<0)return fit;
    float s0[3],e0[3],h0[3];
    fpview::Point(t,pose+at[0]*16+12,s0);fpview::Point(t,pose+at[1]*16+12,e0);fpview::Point(t,pose+at[2]*16+12,h0);
    float d[3];
    fpview::Sub(pose+at[3]*16+12,pose+otherKata*16+12,d);
    const float half=0.5f*fpview::Length(d),scale=Cfg().fpScale,out=hand==kRight ? 1.0f : -1.0f;
    const float* cam=camera.m;   // the camera this draw is made with
    float shoulder[3],pole[3];
    for(int i=0;i<3;++i) {
        const float right=-cam[i],up=cam[4+i],ahead=cam[8+i];
        shoulder[i]=cam[12+i]+scale*(out*half*right+kShoulderDown*up+kShoulderBack*ahead);
        pole[i]=out*kElbowOut*right+kElbowDown*up;
    }
    // The elbow bends the way the animation bends it (docs/re/fp-render-re.md §17): toward the native elbow as seen from
    // the wrist. A pole fixed in the camera (out and down) re-aimed the forearm while the hand kept its turn on the
    // gun: measured 48-80 degrees of added wrist bend (the user's support hand at a right angle to the forearm).
    if(Cfg().fpNativeElbow)for(int i=0;i<3;++i)pole[i]=e0[i]-h0[i];
    float wrist[3];std::memcpy(wrist,h0,12);
    if(snap.onOther[hand] && snap.reloadLeft==0) {
        float move[3];
        if(otherBox && fpview::SnapToBox(otherBox[hand],h0,0.035f*scale,move))
            for(int i=0;i<3;++i)wrist[i]+=move[i];
    }
    fit.hand=fpview::Translate(wrist[0]-h0[0],wrist[1]-h0[1],wrist[2]-h0[2]);
    const bool baseLod=Cfg().debug && snap.body && inst==At<const unsigned char*>(snap.body,kBaseLod+kLodInst);
    if(baseLod && snap.probeAnchored[hand]) {
        // The draw-time probe: the body's mount bone now against the weapon's root T was built from.
        const int mount=BoneIndex(inst,hand==kRight ? L"arms_r" : L"arms_l");
        if(mount>=0) {
            float gap[3];fpview::Sub(pose+mount*16+12,snap.probeAnchor[hand].m+12,gap);
            Own().drawMount=std::fmax(Own().drawMount,fpview::Length(gap));
        }
    }
    if(baseLod) {   // the steadiness probe: the wrist in the camera's frame (the base LOD's)
        DrawOwn& o=Own();
        M4 inverse;float local[3];
        if(fpview::InverseAffine(camera,&inverse)) {
            fpview::Point(inverse,wrist,local);
            if(o.wristHave[hand]) {
                float dd[3];fpview::Sub(local,o.wrist[hand],dd);
                o.wristStep[hand]=std::fmax(o.wristStep[hand],fpview::Length(dd));
            }
            std::memcpy(o.wrist[hand],local,12);o.wristHave[hand]=true;
        }
    }
    // The support hand (on the other hand's weapon): its forearm goes with the hand unturned, the upper arm toward the
    // soldier's own shoulder and, if that would show its open end, down out of the view (fp_view.h SupportArm, 17.4).
    // The hand holding its own weapon keeps the two-bone chain (within reach: its wrist bend measured 10-25 deg).
    fit.ok=false;
    if(snap.onOther[hand] && snap.shoulderOk[hand] && Cfg().fpNativeElbow) {
        float want[3];fpview::Point(camera,snap.shoulder[hand],want);
        fit.ok=fpview::SupportArm(s0,e0,h0,wrist,want,frustum,kSleeve*scale,kSupportWristMost,&fit.upper,&fit.fore);
        if(Cfg().debug){if(fit.ok)++Own().support[hand];else ++Own().supportFallback[hand];}
    }
    if(!fit.ok)fit.ok=fpview::ArmChainTo(s0,e0,h0,wrist,shoulder,pole,&fit.upper,&fit.fore);
    if(baseLod && fit.ok) {
        // The probe: how far the forearm was turned against the hand (the hand keeps its own turn on the gun), deg.
        float e1[3],before[3],after[3];
        fpview::Point(fit.upper,e0,e1);fpview::Sub(h0,e0,before);fpview::Sub(wrist,e1,after);
        if(fpview::Unit(before) && fpview::Unit(after))
            Own().bend[hand]=std::fmax(Own().bend[hand],std::acos(fpview::Clamp(fpview::Dot3(before,after),-1.0f,1.0f))*57.29578f);
    }
    return fit;
}

// A restore record exists only after a complete original-pose copy. Keep the exact native buffer identity:
// skipped LODs have no backup, and a native reallocation during draw must never receive an older buffer's pose.
struct PoseRestore {
    unsigned char* instance=nullptr;float* pose=nullptr;const unsigned char* bones=nullptr;
    int count=0;unsigned reserved=0;
};
// Arm/weapon poses through T, restored after the draw. Non-arm body bones stay native: fp_skin_gpu submits only
// triangles owned by one visible arm, excluding mixed torso/shoulder and opposite-arm faces instead of stretching
// their skinning weights. `t` is each hand's transform (a weapon uses its own hand's twice).
void Pose(unsigned char* inst,const M4* t,bool body,const M4& camera,const fpview::Frustum& frustum,const M4* otherBox,float* backup,PoseRestore* captured=nullptr) noexcept {
    const DrawSnap& d=Snap();
    const auto n=At<std::int32_t>(inst,kInstCount);
    auto pose=At<float*>(inst,kInstPose);
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    if(!pose || !bones || n<=0 || n>kMostBones)return;
    std::memcpy(backup,pose,static_cast<std::size_t>(n)*64);
    if(captured)*captured=PoseRestore{inst,pose,bones,n,0};
    ArmFit fit[2]{};
    if(body && Cfg().fpArmIk && !d.riding && !d.nativeArms)for(int hand=kRight;hand<=kLeft;++hand)fit[hand]=FitArm(inst,backup,t[hand],hand,camera,frustum,otherBox);
    for(std::int32_t i=0;i<n;++i) {
        float* p=pose+i*16;
        const wchar_t* name=At<const wchar_t*>(bones+static_cast<std::size_t>(i)*kBoneStride,0);
        const std::size_t len=name ? std::wcslen(name) : 0;
        const bool left=body && len>=2 && name[len-2]==L'_' && name[len-1]==L'l';
        if(body && (!ArmBone(name) || !d.shown[left ? kLeft : kRight])) {
            // The colour draw uses an arm-only index buffer. Leave body bones intact instead of collapsing mixed
            // shoulder triangles toward the camera (which made long sheets during the sprint).
            continue;
        }
        const int hand=left ? kLeft : kRight;
        M4 moved=fpview::Mul(MatrixAt(reinterpret_cast<const unsigned char*>(p)),t[hand]);
        if(body && fit[hand].ok && name)   // the arm posed for the first person: the upper arm, the forearm, the hand
            moved=fpview::Mul(moved,std::wcsncmp(name,L"jowan",5)==0 ? fit[hand].upper
                                    : std::wcsncmp(name,L"kawan",5)==0 ? fit[hand].fore : fit[hand].hand);
        std::memcpy(p,moved.m,64);
    }
}

void Unpose(unsigned char* inst,const float* backup,const PoseRestore* captured=nullptr) noexcept {
    if(captured && (!captured->pose || captured->instance!=inst))return;
    const auto n=At<std::int32_t>(inst,kInstCount);
    auto pose=At<float*>(inst,kInstPose);
    if(captured && (pose!=captured->pose || n!=captured->count || At<const unsigned char*>(inst,kInstBones)!=captured->bones))return;
    if(pose && n>0 && n<=kMostBones)std::memcpy(pose,backup,static_cast<std::size_t>(n)*64);
}
void RestoreCapturedPoses(unsigned char* const* insts,const float (*backup)[kMostBones*16],const PoseRestore* captured,int count) noexcept {
    for(int i=0;i<count;++i)if(captured[i].pose) {
        __try { Unpose(insts[i],backup[i],&captured[i]); }
        __except(EXCEPTION_EXECUTE_HANDLER){Log("FP pose restore skipped: native instance %p no longer readable",insts[i]);}
    }
}

fpskin::Mask BodyMask(const void* palette) noexcept {
    fpskin::Mask mask{};
    const DrawSnap& d=Snap();
    if(!palette || !ModelOwnerIs(d.body,kBodyModel,d.bodyCtrl))return mask;
    unsigned char* insts[kMostInsts];
    const int instances=InstancesOf(const_cast<unsigned char*>(static_cast<const unsigned char*>(d.body)),insts);
    for(int k=0;k<instances;++k) {
        const auto buffer=At<const unsigned char*>(insts[k],0x68);
        if(!buffer || At<const void*>(buffer,0)!=palette)continue;
        const auto bones=At<const unsigned char*>(insts[k],kInstBones);
        const auto count=At<std::int32_t>(insts[k],kInstCount);
        if(!bones || count<=0 || count>kMostBones)return mask;
        mask.count=static_cast<unsigned>(count);
        for(int i=0;i<count;++i) {
            const auto name=At<const wchar_t*>(bones+static_cast<std::size_t>(i)*kBoneStride,0);
            const auto len=name ? std::wcslen(name) : 0;
            const bool left=len>=2 && name[len-2]==L'_' && name[len-1]==L'l';
            mask.arm[i]=ArmBone(name) && d.shown[left ? kLeft : kRight];
            mask.side[i]=left ? 2 : 1;
        }
        return mask;
    }
    return mask;
}

// Debug=1: an attitude card's readings and its pose as drawn, every 2 s (render thread): the bank / pitch it was given,
// the drawn card's turn and drop against the model's own, and the bone's row lengths (its screen-height units).
std::atomic<ULONGLONG> attitudeLogAt{0};
void AttitudeProbe(const wchar_t* name,const M4& original,const M4& moved,const DrawSnap& d,bool ready) noexcept {
    const ULONGLONG now=GetTickCount64();
    ULONGLONG last=attitudeLogAt.load(std::memory_order_relaxed);
    if(now-last<2000 || !attitudeLogAt.compare_exchange_strong(last,now))return;
    auto len=[](const float* r){return std::sqrt(r[0]*r[0]+r[1]*r[1]+r[2]*r[2]);};
    auto dot=[](const float* a,const float* b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];};
    const float sx=len(original.m),sy=len(original.m+4);
    // The card's turn about its own facing: its drawn x row against the model's x and y rows.
    const float turned=sx>0 && sy>0 ? std::atan2(dot(moved.m,original.m+4)/(sx*sy),dot(moved.m,original.m)/(sx*sx))/0.01745329252f : 0.0f;
    float shift[3];fpview::Sub(moved.m+12,original.m+12,shift);
    const float drop=sy>0 ? dot(shift,original.m+4)/(sy*sy) : 0.0f;
    const auto& r=d.instruments;
    Log("FP attitude %ls: ready %d flight %d pitch %.1f roll %.1f deg -> card turned %.1f deg, dropped %.4f (rows %.4f %.4f %.4f)",
        name,ready,r.flight,r.value[instruments::pitch],r.value[instruments::roll],turned,drop,sx,sy,len(original.m+8));
}

// The high-rate renderer blends a vehicle by pose[0], but a cockpit follows an animated child
// (e.g. Nix's torso). Fit the *drawn* eye back to its camera-relative placement. Use one
// transform for the bezel, widgets and seat, including the non-panoramic kits mounted directly
// on a hull bone. This is a reversible local draw edit, never a write to the native simulation.
void AlignSeat(unsigned char* inst,float* pose,int n,const M4& camera,const DrawSnap& d) noexcept {
    if(!d.seatInViewOk || !fpview::Finite(camera))return;
    wchar_t name[24];
    std::swprintf(name,_countof(name),L"vc_eye_%d",d.rideSeat);
    const int index=BoneIndex(inst,name);
    if(index<0 || index>=n)return;
    M4 eye,inverse;
    if(!fpview::Orthonormal(MatrixAt(reinterpret_cast<const unsigned char*>(pose+index*16)),&eye) ||
       !fpview::InverseAffine(eye,&inverse))return;
    const M4 correction=fpview::Mul(inverse,fpview::Mul(d.seatInView,camera));
    if(!fpview::Finite(correction))return;
    for(int i=0;i<n;++i) {
        float* row=pose+i*16;
        const M4 adjusted=fpview::Mul(MatrixAt(reinterpret_cast<const unsigned char*>(row)),correction);
        std::memcpy(row,adjusted.m,64);
    }
}

void InstrumentPose(unsigned char* inst,float* backup,PoseRestore* captured=nullptr,const M4* camera=nullptr) noexcept {
    const DrawSnap& d=Snap();
    const auto n=At<std::int32_t>(inst,kInstCount);
    auto pose=At<float*>(inst,kInstPose);
    const auto bones=At<const unsigned char*>(inst,kInstBones);
    if(!pose || !bones || n<=0 || n>kMostBones)return;
    std::memcpy(backup,pose,static_cast<std::size_t>(n)*64);
    if(captured)*captured=PoseRestore{inst,pose,bones,n,0};
    if(camera)AlignSeat(inst,pose,n,*camera,d);
    for(int i=0;i<n;++i) {
        const auto name=At<const wchar_t*>(bones+static_cast<std::size_t>(i)*kBoneStride,0);
        // A panoramic seat: the vehicle's own bones (its hull, its shell regions) folded; the kit rides vc_pan_.
        // Its arms stay (cockpit_instruments.h PanoramicArm): where the vehicle's blows land.
        if(d.panoramic && (!name || std::wcsncmp(name,L"vc_",3)!=0 || std::wcsncmp(name,L"vc_shell_",9)==0) &&
           !instruments::PanoramicArm(name)) {
            const M4 original=MatrixAt(reinterpret_cast<const unsigned char*>(pose+i*16));
            const M4 moved=fpview::Collapse(original.m+12);
            std::memcpy(pose+i*16,moved.m,64);
            continue;
        }
        if(name && std::wcsncmp(name,L"vc_boot_",8)==0) {
            int seat=-1,step=-1,kind=-1;
            const bool shown=swscanf_s(name,L"vc_boot_%d_%d_%d",&seat,&step,&kind)==3 && d.panoramic && seat==d.rideSeat &&
                             instruments::BootShown(d.boot,step,kind);
            if(!shown) {
                const M4 original=MatrixAt(reinterpret_cast<const unsigned char*>(pose+i*16));
                const M4 moved=fpview::Collapse(original.m+12);
                std::memcpy(pose+i*16,moved.m,64);
            }
            continue;
        }
        if(name && std::wcsncmp(name,L"vc_shell_",9)==0) {
            unsigned mask=0,parent=0;
            if(swscanf_s(name,L"vc_shell_%u_%u",&mask,&parent)==2) {
                const M4 original=MatrixAt(reinterpret_cast<const unsigned char*>(pose+i*16));
                const M4 moved=instruments::ShellPose(original,mask,d.rideSeat);
                std::memcpy(pose+i*16,moved.m,64);
            }
            continue;
        }
        if(!name || std::wcsncmp(name,L"vc_i_",5)!=0)continue;
        int seat=-1,screen=-1,field=-1,place=0,segment=0;wchar_t mode=0;
        const int fields=swscanf_s(name,L"vc_i_%d_%d_%lc_%d_%d_%d",&seat,&screen,&mode,1u,&field,&place,&segment);
        if(fields<4 || ((mode==L'd' || mode==L'D' || mode==L'Z' || mode==L'p' || mode==L'j') && fields!=6))continue;
        if(mode==L'j') {   // a control stick: the rider's own seat's leans with its stick, any other stays upright
            if(seat!=d.rideSeat || field<0 || field>1)continue;
            const M4 original=MatrixAt(reinterpret_cast<const unsigned char*>(pose+i*16));
            const M4 moved=instruments::StickPose(original,d.stick[2*field],d.stick[2*field+1],place);
            std::memcpy(pose+i*16,moved.m,64);
            continue;
        }
        const instruments::SeatPose how=instruments::SeatPoseOf(seat==d.rideSeat,mode,field,place,fields);
        if(how==instruments::SeatPose::skip)continue;
        const bool ready=d.instrumentsReady && how==instruments::SeatPose::live &&
                         (!d.panoramic || instruments::BootScreensOn(d.boot));
        const M4 original=MatrixAt(reinterpret_cast<const unsigned char*>(pose+i*16));
        const M4 moved=instruments::Pose(original,mode,field,place,segment,d.instruments,ready);
        std::memcpy(pose+i*16,moved.m,64);
        if(mode==L'g' && Cfg().debug)AttitudeProbe(name,original,moved,d,ready);
    }
}

void LogPass(Part part,int pass) noexcept {
    if(!Cfg().debug || pass<0 || pass>5 || part==Part::stowed || part==Part::instruments)return;
    ++passLog[part==Part::body ? 0 : 1][pass];
    const ULONGLONG now=GetTickCount64();
    if(now-passLogAt<5000)return;
    if(passLogAt)Log("FP draws in 5 s by pass 0/1/2/3/5: body %d/%d/%d/%d/%d, weapons in hand %d/%d/%d/%d/%d (weapons %d)",
                     passLog[0][0],passLog[0][1],passLog[0][2],passLog[0][3],passLog[0][5],
                     passLog[1][0],passLog[1][1],passLog[1][2],passLog[1][3],passLog[1][5],Snap().weaponCount);
    std::memset(passLog,0,sizeof(passLog));passLogAt=now;
}

// Debug=1: a model not the player's drawn (colour pass) where the weapon in the right hand really is: what it is.
void NearWeapon(const void* model,int pass) noexcept {
    static const void* logged[8]{};
    static int next=0;
    const DrawSnap& snap=Snap();
    if(!Cfg().debug || pass!=1 || snap.inHandCount<=0 || !snap.inHand[0] || SnapHand(snap,snap.inHand[0])<0)return;
    M4 root,gun;
    if(!RootPose(static_cast<const unsigned char*>(model),&root) || !RootPose(static_cast<const unsigned char*>(snap.inHand[0]),&gun))return;
    const float d[3]={root.m[12]-gun.m[12],root.m[13]-gun.m[13],root.m[14]-gun.m[14]};
    if(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]>0.3f*0.3f)return;
    for(const void* l:logged)if(l==model)return;
    logged[next]=model;next=(next+1)%8;
    const auto weapon=static_cast<const unsigned char*>(snap.inHand[0])-kWeaponModel;
    const long long off=static_cast<const unsigned char*>(model)-weapon;
    Log("FP a model %p drawn at the weapon %p's place: vtable +0x%llX, weapon%+lld",model,static_cast<const void*>(weapon),
        static_cast<unsigned long long>(At<const unsigned char*>(model,0)-image),off);
}

// The camera a draw is made with: its native view (view+0x20: the camera's inverse, X and Z negated, §2026-10-17)
// undone; without one (offline) the camera matrix the published viewmodel was built on.
M4 DrawCamera(const void* view) noexcept {
    if(view && Readable(view,0x60)) {
        M4 native;std::memcpy(native.m,static_cast<const unsigned char*>(view)+0x20,64);
        for(int row=0;row<4;++row){native.m[row*4]*=-1;native.m[row*4+2]*=-1;}
        M4 camera;
        if(fpview::InverseAffine(native,&camera))return camera;
    }
    return Snap().camera;
}

// The view a draw is made with as a frustum: its camera's axes (the first row points to the screen's left), the
// projection's scales (view+0x60, row-major: [0] x, [5] y) and the near clip this file sets. Offline: 90 degrees wide.
fpview::Frustum DrawFrustum(const void* view,const M4& camera) noexcept {
    fpview::Frustum f{};
    for(int i=0;i<3;++i){f.right[i]=-camera.m[i];f.up[i]=camera.m[4+i];f.ahead[i]=camera.m[8+i];f.eye[i]=camera.m[12+i];}
    f.xs=1.0f;f.ys=16.0f/9.0f;
    if(view && Readable(view,0xA0)) {
        const float* proj=reinterpret_cast<const float*>(static_cast<const unsigned char*>(view)+0x60);
        if(std::isfinite(proj[0]) && std::isfinite(proj[5]) && std::fabs(proj[0])>0.05f && std::fabs(proj[5])>0.05f)
            {f.xs=std::fabs(proj[0]);f.ys=std::fabs(proj[5]);}
    }
    f.nearClip=Cfg().fpNear>0.0f ? Cfg().fpNear : 0.1f;
    return f;
}

// The T of each hand for drawing the skeleton instance `inst` of a part (docs/re/fp-render-re.md §17): its anchor as this
// draw's pose array has it (a weapon's root; the body's mount bone) put where the camera step placed it in the camera's
// frame, seen from this draw's camera: T = anchor_now^-1 * L * C_draw. So the hold neither follows the update steps the
// game took after the camera step (the walk's and the jump's twitch) nor a camera the draw does not use. False: no
// placement (the camera step's T is used).
bool DrawTransforms(const unsigned char* inst,Part part,int hand,const M4& camera,M4* t) noexcept {
    const DrawSnap& d=Snap();
    const auto pose=At<const float*>(inst,kInstPose);
    if(!pose)return false;
    if(part==Part::inHand) {
        M4 inv;
        if(!d.placeWeaponOk[hand] || !fpview::InverseAffine(MatrixAt(reinterpret_cast<const unsigned char*>(pose)),&inv))return false;
        t[0]=t[1]=fpview::Mul(fpview::Mul(inv,d.placeWeapon[hand]),camera);
        return fpview::Finite(t[0]);
    }
    for(int k=kRight;k<=kLeft;++k) {
        const int at=d.placeBodyOk[k] ? BoneIndex(inst,d.bodyMount[k]) : -1;
        M4 inv;
        if(at<0 || !fpview::InverseAffine(MatrixAt(reinterpret_cast<const unsigned char*>(pose+at*16)),&inv))return false;
        t[k]=fpview::Mul(fpview::Mul(inv,d.placeBody[k]),camera);
        if(!fpview::Finite(t[k]))return false;
    }
    return true;
}

// Debug=1: the draws' half of the probe (DrawOwn), logged by the render thread itself every 5 s (half a second through
// a reload), as Probe logs the camera step's.
void DrawProbe() noexcept {
    DrawOwn& o=Own();
    const ULONGLONG now=GetTickCount64();
    if(!o.loggedAt){o.loggedAt=now;return;}
    if(now-o.loggedAt<(Snap().reloadLeft>0 ? 500u : 5000u))return;
    o.loggedAt=now;
    for(int hand=kRight;hand<=kLeft;++hand) {
        Log("FP probe %s draw: wrist in the camera (%.3f,%.3f,%.3f), most moved %.4f | the forearm turned against the hand by %.1f deg at most; support arm %u draws, chain fallback %u",
            hand==kRight ? "right" : "left",o.wrist[hand][0],o.wrist[hand][1],o.wrist[hand][2],o.wristStep[hand],
            o.bend[hand],o.support[hand],o.supportFallback[hand]);
        o.wristStep[hand]=o.bend[hand]=0.0f;o.support[hand]=o.supportFallback[hand]=0;
    }
    Log("FP probe draws: %u weapon draws (thread %u), the drawn root %.4f m at most from the camera step's; the body's mount bone %.4f m",
        o.draws,o.drawThread,o.drawRoot,o.drawMount);
    o.draws=0;o.drawRoot=o.drawMount=0.0f;
}

// Only an owned viewmodel enters this stack frame. Native/foreign models keep the small fast path, while each
// posed invocation (including nested calls) owns its independent backup for the duration of the native draw.
__declspec(noinline) void DrawOwnedModel(void* model,void* ctx,int pass,void* view,Part part,int hand,DrawFn next) {
    if(pass==1 && part!=Part::instruments)Drew1(model);
    if(Cfg().debug && pass==1) {
        // The draw-time probe: has the weapon's root moved since the camera step built T from it (the drawn weapon
        // then moves in the view), and does the body's mount bone still meet it (else the hand leaves the grip)?
        __try {
            if(part==Part::inHand && Snap().probeAnchored[hand]) {
                M4 root;
                if(RootPose(static_cast<const unsigned char*>(model),&root)) {
                    DrawOwn& o=Own();
                    float d[3];fpview::Sub(root.m+12,Snap().probeAnchor[hand].m+12,d);
                    o.drawRoot=std::fmax(o.drawRoot,fpview::Length(d));++o.draws;
                    o.drawThread=GetCurrentThreadId();
                }
            }
            DrawProbe();
        } __except(EXCEPTION_EXECUTE_HANDLER){}
    }
    unsigned char* insts[kMostInsts];
    // A draw may re-enter another owned model, and separate render workers must never share a backup. The native
    // pose belongs to this invocation until it is returned; a global/thread-global scratch array cannot own it.
    alignas(16) float saved[kMostInsts][kMostBones*16];
    PoseRestore captured[kMostInsts]{};
    int n=0;
    __try {
        const DrawSnap& d=Snap();
        if(part==Part::instruments || (d.viewOk[kRight] && d.viewOk[kLeft])) {
            const M4 stepT[2]={part==Part::body ? d.view[kRight] : d.view[hand],part==Part::body ? d.view[kLeft] : d.view[hand]};
            const M4 camera=DrawCamera(view);
            const fpview::Frustum frustum=DrawFrustum(view,camera);
            // A free hand's weapon box, placed as the draw shows that weapon (its box along its own axes, at the
            // other hand's placement, from this draw's camera).
            M4 otherBox[2]{};
            for(int k=kRight;k<=kLeft;++k) {
                if(part==Part::body && d.onOther[k] && d.placeWeaponOk[1-k] && d.boundsOk[1-k])
                    otherBox[k]=fpview::Mul(fpview::Mul(d.bounds[1-k],d.placeWeapon[1-k]),camera);
                else otherBox[k]=d.otherBox[k];
            }
            n=InstancesOf(static_cast<unsigned char*>(model),insts);
            for(int i=0;i<n;++i) {
                if(part==Part::instruments){InstrumentPose(insts[i],saved[i],&captured[i],view ? &camera : nullptr);continue;}
                M4 t[2];
                const bool drawn=!d.riding && DrawTransforms(insts[i],part,hand,camera,t);
                if(!drawn){t[0]=stepT[0];t[1]=stepT[1];}
                Pose(insts[i],t,part==Part::body,camera,frustum,otherBox,saved[i],&captured[i]);
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){RestoreCapturedPoses(insts,saved,captured,n);n=0;}
    if(part==Part::body)fpskin::Begin(fpskin::Mask{}); // the mesh draw selects its actual LOD palette
    next(model,ctx,pass,view);
    if(part==Part::body)fpskin::End();
    RestoreCapturedPoses(insts,saved,captured,n);
}

void DrawSelected(void* model,void* ctx,int pass,void* view) {
    const DrawFn next=NextDraw(model);
    Part part=Part::none;
    int hand=kRight;
    __try { part=PartOf(model,&hand); } __except(EXCEPTION_EXECUTE_HANDLER){part=Part::none;}
    const bool on=Snap().on;
    if(part!=Part::none)LogPass(part,pass);
    else if(!on && model==watched.load(std::memory_order_relaxed))LogPass(Part::inHand,pass);
    else if(on){__try { NearWeapon(model,pass); } __except(EXCEPTION_EXECUTE_HANDLER){}}
    if(part==Part::none || pass==3 || pass==4 || pass>5){next(model,ctx,pass,view);return;}
    if((pass==0 && part!=Part::instruments) || part==Part::stowed)return;
    DrawOwnedModel(model,ctx,pass,view,part,hand,next);
}

// --- A model drawn moved (render_offset.h) ---
// The table the game thread writes (Set / Clear) and the render thread reads under its lock (shared). A row is a vehicle
// by identity (its address and its control block, the ObjRef's) and its model (+0xE40); a draw matches it only while
// the drawn model's owner still is that object and not removed (ModelOwnerIs: a pooled address is not its identity, a
// hull deleted by the native sync on a guest is matched no more from its delete on, before the arrival's own tick ends
// the row). kOffsetsMost rows; a model drawn moved is a support arrival's, a handful at once.
constexpr int kOffsetsMost=16;
struct OffsetRow { const void* model; const void* ctrl; float move[16]; };
OffsetRow offsets[kOffsetsMost]{};
int offsetCount=0;
SRWLOCK offsetLock=SRWLOCK_INIT;

// The streaming world moved the local origin. A camera's edit is told by its bytes (fp_view.h ReturnCameraWrite): both its
// eyes move as the camera's did. The rest of a State's world matrices are made anew by its next camera step.
OriginShiftHook originShift([](const float* off) noexcept {
    // A move of world points, p' = p x m: the same one between the moved places.
    const auto carry=[off](float* m) noexcept { for(int k=0;k<3;++k)m[12+k]+=off[k]-(off[0]*m[k]+off[1]*m[4+k]+off[2]*m[8+k]); };
    for(State& s:states) {
        for(Flash& f:s.flashes)if(f.model || f.effect)AddOffset(f.m+12,off);
        if(s.cameraApplied.cam){AddOffset(s.cameraApplied.edit.before.m+12,off);AddOffset(s.cameraApplied.edit.written.m+12,off);}
        if(s.have)AddOffset(s.pos,off);
        for(int hand=0;hand<2;++hand)if(s.viewOk[hand])carry(s.view[hand].m);
        s.aimHitHave=false;   // the ray is asked again
        if(s.seatMotion.ready)AddOffset(s.seatMotion.last,off);
    }
    AcquireSRWLockExclusive(&offsetLock);
    for(int i=0;i<offsetCount;++i)carry(offsets[i].move);
    ReleaseSRWLockExclusive(&offsetLock);
});
std::atomic<int> offsetLive{0};   // rows set: the draws skip the lock while none
thread_local int offsetDepth=0;    // a draw inside a moved model's draw: not moved twice
// Each drawing thread's copy of the poses it moved (its own: the shadow and the colour passes may draw on other threads):
// the poses as they were and as it wrote them, kMostInsts x kMostBones bones. Allocated on the thread's first moved draw.
struct OffsetPoses { float before[kMostInsts][kMostBones*16]; float wrote[kMostInsts][kMostBones*16]; };
thread_local OffsetPoses* offsetPoses=nullptr;
// The translucent draw (AnimationModel slot 2 0x6C2C10, 4 arguments: the model, the context, and two of the draw's; H):
// chained per vtable as a model of it is first moved.
using TranslucentFn=void(__fastcall*)(void*,void*,void*,void*);
constexpr unsigned kTranslucentDraw=0x6C2C10;
constexpr std::size_t kTranslucentSlot=2,kTranslucentOwnPose=0x482,kOffsetOwner=0xE40;
struct HookedTranslucent { const void* vtable; TranslucentFn next; };
HookedTranslucent translucent[8]{};
int translucentCount=0;
SRWLOCK translucentLock=SRWLOCK_INIT;

// While alive, `model` drawn where its row says. The draw pose array ([inst+0x30]) is the game thread's: the vehicle's
// update copies its bones' world matrices into it every step (0x1100F10 from slot 3 via 0x6C06A0; sazabi-re.md §2), and
// the draw reads it in place (fp-render-re.md §2). So nothing is multiplied back after the draw (a rounding drift, and a
// fresh copy the update wrote meanwhile turned into a wrong one): each bone is put back to what it was only while it
// still holds what this draw wrote; a bone the update rewrote during the draw keeps the update's.
class OffsetScope {
public:
    explicit OffsetScope(void* model) noexcept {
        if(offsetLive.load(std::memory_order_acquire)<=0 || offsetDepth>0)return;
        float move[16];
        bool found=false;
        AcquireSRWLockShared(&offsetLock);
        for(int i=0;i<offsetCount;++i)if(offsets[i].model==model) {
            found=ModelOwnerIs(model,kOffsetOwner,offsets[i].ctrl);
            if(found)std::memcpy(move,offsets[i].move,sizeof move);
            break;
        }
        ReleaseSRWLockShared(&offsetLock);
        if(!found)return;
        if(!offsetPoses)offsetPoses=static_cast<OffsetPoses*>(HeapAlloc(GetProcessHeap(),0,sizeof(OffsetPoses)));
        if(!offsetPoses)return;
        bool faulted=false;
        __try { Move(static_cast<unsigned char*>(model),move); } __except(EXCEPTION_EXECUTE_HANDLER){faulted=true;}
        if(faulted){PutBack();n_=0;return;}   // a model torn down under the draw: drawn as it is
        if(n_>0)++offsetDepth;
    }
    ~OffsetScope() {
        if(n_<=0)return;
        --offsetDepth;
        PutBack();
    }
    OffsetScope(const OffsetScope&)=delete;
    OffsetScope& operator=(const OffsetScope&)=delete;
private:
    void Move(unsigned char* model,const float* m) noexcept {
        unsigned char* insts[kMostInsts];
        const int count=InstancesOf(model,insts);
        const M4 move=MatrixAt(reinterpret_cast<const unsigned char*>(m));
        for(int k=0;k<count;++k) {
            const auto bones=At<std::int32_t>(insts[k],kInstCount);
            float* const pose=At<float*>(insts[k],kInstPose);
            if(!pose || bones<=0 || bones>kMostBones)continue;
            float* const before=offsetPoses->before[n_];
            float* const wrote=offsetPoses->wrote[n_];
            std::memcpy(before,pose,static_cast<std::size_t>(bones)*64);
            for(std::int32_t i=0;i<bones;++i) {
                const M4 moved=fpview::Mul(MatrixAt(reinterpret_cast<const unsigned char*>(before+i*16)),move);
                std::memcpy(wrote+i*16,moved.m,64);
            }
            insts_[n_]=insts[k];poses_[n_]=pose;bones_[n_]=bones;++n_;
            std::memcpy(pose,wrote,static_cast<std::size_t>(bones)*64);
        }
    }
    void PutBack() noexcept { __try { Restore(); } __except(EXCEPTION_EXECUTE_HANDLER){} }
    void Restore() noexcept {
        for(int k=0;k<n_;++k) {
            // The instance's array as it was moved (a model rebuilt in the draw: not touched).
            if(At<float*>(insts_[k],kInstPose)!=poses_[k] || At<std::int32_t>(insts_[k],kInstCount)!=bones_[k])continue;
            const float* const before=offsetPoses->before[k];
            const float* const wrote=offsetPoses->wrote[k];
            for(std::int32_t i=0;i<bones_[k];++i) {
                float* const p=poses_[k]+i*16;
                if(std::memcmp(p,wrote+i*16,64)==0)std::memcpy(p,before+i*16,64);
            }
        }
    }
    unsigned char* insts_[kMostInsts]{};
    float* poses_[kMostInsts]{};
    std::int32_t bones_[kMostInsts]{};
    int n_=0;
};
TranslucentFn NextTranslucent(const void* model) noexcept {
    const void* vt=At<const void*>(model,0);
    TranslucentFn next=reinterpret_cast<TranslucentFn>(image+kTranslucentDraw);
    AcquireSRWLockShared(&translucentLock);
    for(int i=0;i<translucentCount;++i)if(translucent[i].vtable==vt){next=translucent[i].next;break;}
    ReleaseSRWLockShared(&translucentLock);
    return next;
}
void __fastcall TranslucentHook(void* model,void* ctx,void* a,void* b) {
    if(boardrig::Stowed(model))return;
    // Its own-pose path (model +0x482 set) builds the palette from the bone records again (0x11009A0 into model+0xC8),
    // not from the draw poses moved here: such a model's glass is drawn where the body is (logged once by Set).
    OffsetScope moved(model);
    NextTranslucent(model)(model,ctx,a,b);
}
bool HookTranslucentOf(void** vt) noexcept {
    AcquireSRWLockExclusive(&translucentLock);
    bool ok=false;
    for(int i=0;i<translucentCount;++i)if(translucent[i].vtable==vt)ok=true;
    if(!ok && vt && translucentCount<static_cast<int>(sizeof(translucent)/sizeof(translucent[0])) &&
       vt[kTranslucentSlot]==image+kTranslucentDraw) {
        void* next=nullptr;
        if(edf::ChainVtableSlot(vt+kTranslucentSlot,reinterpret_cast<void*>(&TranslucentHook),&next)) {
            translucent[translucentCount++]=HookedTranslucent{vt,reinterpret_cast<TranslucentFn>(next)};
            ok=true;
        }
    }
    ReleaseSRWLockExclusive(&translucentLock);
    return ok;
}

void __fastcall DrawHook(void* model,void* ctx,int pass,void* view) {
    if(boardrig::Stowed(model))return;
    fpskin::ModelScope maskScope;
    OffsetScope moved(model);   // render_offset.h: every pass (the shadow's too) of a model drawn moved
    if(pass==3 || pass==4 || pass>5){NextDraw(model)(model,ctx,pass,view);return;}
    // The magnified view sees from the shoulder camera when opening the scope from third person.
    // Omit its owner's body in the lens pass while preserving their main view and shadow.
    if(const auto* owner=InfantryScopeLensOwner(view); owner && model==owner+kBodyModel)return;
    State* state=ViewState(view);
    if(!state){NextDraw(model)(model,ctx,pass,view);return;}
    StateScope scope(state);
    const DrawSnapScope taken;
    if(!taken){NextDraw(model)(model,ctx,pass,view);return;}
    DrawSelected(model,ctx,pass,view);
}

using MeshFn=void(__fastcall*)(void*,void*,int,std::uint8_t,void*);
void __fastcall MeshHook(void* mesh,void* ctx,int pass,std::uint8_t flag,void* cache) {
    const bool skin=fpskin::Active();
    if(!skin && !thermal::WantsCapture()){
        reinterpret_cast<MeshFn>(image+kMeshDraw)(mesh,ctx,pass,flag,cache);
        thermal::ObserveSurface(At<ID3D11DeviceContext*>(ctx,8),pass);
        gpufx::ObserveSurface(At<ID3D11DeviceContext*>(ctx,8),pass);
        return;
    }
    // Repeat the supported native helper's prepare/bind/flush sequence, replacing only its DrawIndexed submission.
    // No COM vtable hooks: Steam's graphics wrapper may replace those while a frame is being built.
    using PrepareFn=std::int64_t(__fastcall*)(void*,void*,int,int,std::uint8_t);
    using PassFn=void(__fastcall*)(void*,void*,std::int64_t,std::uint64_t);
    using FlushFn=void(__fastcall*)(void*,ID3D11DeviceContext*);
    const auto technique=reinterpret_cast<PrepareFn>(image+kMeshPrepare)(mesh,ctx,pass,0,flag);
    if(technique<0)return;
    const auto descriptor=At<const unsigned char*>(mesh,0);
    void* const material=At<void*>(mesh,8);
    void* const holder=At<void*>(material,0);
    const auto program=At<const unsigned char*>(holder,0);
    const auto table=At<const unsigned char*>(program,0x58);
    const auto passes=At<std::uint64_t>(table,static_cast<std::size_t>(technique)*0x20+0x18);
    const auto count=At<unsigned>(descriptor,0x18);
    auto context=At<ID3D11DeviceContext*>(ctx,8);
    for(std::uint64_t i=0;i<passes;++i) {
        reinterpret_cast<PassFn>(image+kMeshPass)(ctx,holder,technique,i);
        if(At<unsigned>(ctx,0x78))reinterpret_cast<FlushFn>(image+kFlushDrawState)(static_cast<unsigned char*>(ctx)+0x20,context);
        if(skin) {
            ID3D11Buffer* palette=nullptr;context->VSGetConstantBuffers(1,1,&palette);
            fpskin::Mask mask{};
            __try { mask=BodyMask(palette); } __except(EXCEPTION_EXECUTE_HANDLER){}
            if(palette)palette->Release();
            fpskin::Begin(mask);
            fpskin::Submit(context,count,0,0);
            thermal::CaptureIndexed(context,count,0,0);
        } else {
            // Test the same native depth/stencil state before the opaque draw writes depth. Sampling afterward
            // with EQUAL would heat a coplanar fragment which native LESS rejected. Capture restores GPU state.
            thermal::CaptureIndexed(context,count,0,0);
            context->DrawIndexed(count,0,0);
            crew::coverage::Count(0,crew::coverage::Op::DrawIndexed,crew::coverage::Path::Game11);
        }
    }
    if(cache) {
        Put<void*>(cache,0,passes==1 ? material : nullptr);
        Put<std::int64_t>(cache,8,passes==1 ? technique : -1);
    }
}

void* nextLaserDraw=nullptr;
// The laser sight's start as the game builds it (WeaponAttachment_LaserSight slot 2, 0x6890A0, H): the weapon's first
// muzzle entry ([weapon+0x1D0], count +0x1E0, 0xF0 each; fp-soldier-re.md §2.1) at its +0x90, the local matrix (+0x10)
// times its bone's world record (+0 -> +0xB0, 0x6969A0), less 0.02 (0x17AA990) of that matrix's up row; slot 3
// (0x688970) copies it to the draw's +0x120. Both run in the update steps, not at this draw: the bone record and the
// muzzle entry are written by the weapon's own update (slot 5 -> 0x6934F0 -> 0x6969A0) on its own schedule, and the
// draws run up to three steps behind (§17). So the start the draw finds belongs to some step, the weapon's drawn pose to
// another: moving or jumping, the line left the gun (the user, 2026-10-19: 「跳或者移动的时候红外瞄准的线没有实时跟随」).
// The start is rebuilt here from the very pose array the weapon is drawn with: local x pose[bone], then for the first
// person through that draw's own T (DrawTransforms), the one the viewmodel is drawn with.
constexpr std::size_t kLaserStart=0x120,kLaserEnd=0x130;
constexpr float kLaserBelow=0.02f,kLaserBeam=10.0f;
// The muzzle's matrix in the weapon's draw pose and the skeleton instance holding its bone; false: not readable as one.
bool LaserMuzzle(const unsigned char* weapon,unsigned char** inst,M4* out,std::uint64_t port=0) noexcept {
    if(!Readable(weapon,kWeaponModel+kBaseLod+kLodInst+8))return false;
    const unsigned char* const muzzle=edf::MuzzleAt(weapon,port);
    if(!muzzle)return false;
    const auto bone=At<const unsigned char*>(muzzle,0);
    unsigned char* insts[kMostInsts];
    const int n=InstancesOf(const_cast<unsigned char*>(weapon)+kWeaponModel,insts);
    for(int i=0;i<n;++i) {
        if(!Readable(insts[i],kInstPose+8))continue;
        const auto bones=At<const unsigned char*>(insts[i],kInstBones);
        const auto bonesCount=At<std::int32_t>(insts[i],kInstCount);
        const auto pose=At<const unsigned char*>(insts[i],kInstPose);
        if(!bones || !pose || bonesCount<=0 || bonesCount>kMostBones || bone<bones)continue;
        const auto off=static_cast<std::size_t>(bone-bones);
        if(off%kBoneStride || off/kBoneStride>=static_cast<std::size_t>(bonesCount))continue;
        const std::size_t at=off/kBoneStride;
        if(!Readable(pose+at*64,64))continue;
        // The same muzzle matrix a shot is built with (edf::MuzzleWorld), its bone's pose this draw's.
        if(!edf::MuzzleWorld(muzzle,reinterpret_cast<const float*>(pose+at*64),out->m))return false;
        *inst=insts[i];
        return fpview::Finite(*out);
    }
    return false;
}
// The start of the drawn line: `m`'s place less kLaserBelow of its up row (as 0x6890A0 builds it).
void LaserStartOf(const M4& m,float* out) noexcept {
    for(int j=0;j<3;++j)out[j]=m.m[12+j]-kLaserBelow*m.m[4+j];
}
// The drawn beam's far end (slot 3 0x688970, H: +0x130 = the start plus kLaserBeam m along the unit ray, 0x688BA6..0x688BF3)
// for a muzzle matrix `m`: its start (LaserStartOf) plus kLaserBeam along its forward row. False: no direction.
bool LaserEndOf(const M4& m,const float* from,float* out) noexcept {
    const float len=std::sqrt(m.m[8]*m.m[8]+m.m[9]*m.m[9]+m.m[10]*m.m[10]);
    if(!(len>1e-6f))return false;
    for(int j=0;j<3;++j)out[j]=from[j]+kLaserBeam*m.m[8+j]/len;
    return true;
}
bool FinitePoint(const float* p) noexcept { return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]); }
void LaserDrawSelected(void* object,void* ctx,int pass,void* view) {
    auto draw=static_cast<unsigned char*>(object);
    float savedStart[4]{},savedEnd[4]{};bool moved=false,movedEnd=false;
    __try {
        // object is the attachment's umbra base (+0x10); attachment+8 owns the weapon. The render-only endpoints
        // are object+0x120 (the beam's start) and +0x130 (kLaserBeam m on along it); the dot is at the hit (+0x150).
        // In first person the whole drawn beam is the viewmodel's: its start at the drawn muzzle and its far end along the
        // drawn bore, the bore the hit itself was cast along (LaserCastHook): beam, dot and gun share one pose, the
        // viewmodel's recoil included (the user, 2026-10-25: 「后坐力的红点会动，但是模型不会动」).
        const auto weapon=At<const unsigned char*>(draw-0x10,8);
        if(weapon && boardrig::Stowed(weapon+kWeaponModel))return;
        const DrawSnap& d=Snap();
        const int hand=d.on && !d.riding && weapon ? SnapHand(d,weapon+kWeaponModel) : -1;
        unsigned char* inst=nullptr;M4 muzzle;
        const bool posed=weapon && LaserMuzzle(weapon,&inst,&muzzle);
        float from[3],to[3];bool have=false,haveEnd=false;
        if(hand>=0 && d.viewOk[hand]) {
            M4 t[2];
            if(posed && DrawTransforms(inst,Part::inHand,hand,DrawCamera(view),t)) {
                const M4 drawn=fpview::Mul(muzzle,t[0]);
                LaserStartOf(drawn,from);have=true;
                haveEnd=LaserEndOf(drawn,from,to);
            } else {
                // No drawn pose to place it by: the camera step's T on the native beam (the viewmodel's own fallback).
                float native[4];std::memcpy(native,draw+kLaserStart,16);fpview::Point(d.view[hand],native,from);have=true;
                std::memcpy(native,draw+kLaserEnd,16);fpview::Point(d.view[hand],native,to);haveEnd=true;
            }
        } else if(posed) {
            LaserStartOf(muzzle,from);have=true;   // third person, any soldier's: the gun as it is drawn
        }
        if(have && FinitePoint(from)) {
            std::memcpy(savedStart,draw+kLaserStart,16);
            std::memcpy(draw+kLaserStart,from,12);moved=true;
            if(haveEnd && FinitePoint(to)) {
                std::memcpy(savedEnd,draw+kLaserEnd,16);
                std::memcpy(draw+kLaserEnd,to,12);movedEnd=true;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    reinterpret_cast<DrawFn>(nextLaserDraw)(object,ctx,pass,view);
    if(moved)std::memcpy(draw+kLaserStart,savedStart,16);
    if(movedEnd)std::memcpy(draw+kLaserEnd,savedEnd,16);
}

void __fastcall LaserDrawHook(void* object,void* ctx,int pass,void* view) {
    if(pass==3 || pass==4 || pass>5 || !Cfg().enabled){reinterpret_cast<DrawFn>(nextLaserDraw)(object,ctx,pass,view);return;}
    // Not a first-person view (or none published): no snapshot, so LaserDrawSelected takes the third-person path.
    State* state=ViewState(view);
    if(!state){LaserDrawSelected(object,ctx,pass,view);return;}
    StateScope scope(state);
    const DrawSnapScope taken;
    if(!taken){LaserDrawSelected(object,ctx,pass,view);return;}
    LaserDrawSelected(object,ctx,pass,view);
}

// --- The laser's ray (the red dot) ---
// The dot is not drawn from the start above: the attachment's update (slot 2 0x6890A0, H) casts a ray from the real muzzle
// entry's start along its forward row (0x6891xx: start = entry +0xC0 - 0.02 x +0xA0, the ray = +0xB0 x range +0xB4) with
// 0x11A70B0(query, world+0x10, &start, &end, ...) at 0x68934C, then a second query 0x11A7480 from the same two locals
// (0x68935E), writes the hit to +0xC0 (+0xB8 its kind) and puts the dot object [+0xD0] there (0x689514). In first person
// that ray was the third-person body's gun (its bone records), the gun drawn the viewmodel straightened in front of the
// camera with its own recoil (fp_motion.h): whatever moved the real bore moved the dot and not the gun, and the gun's kick
// never reached the dot (the user, 2026-10-25: 「后坐力的红点会动，但是模型不会动」). One pose now: for the player's own
// weapon in hand in first person the cast's two locals are replaced, before 0x11A70B0 reads them, by the same start and
// bore through the viewmodel's placement (placeWeapon x the camera it was built on, the T the gun is drawn by), the
// range kept. Only the cast's inputs on slot 2's own stack change: the attachment's +0x90 / +0xA0, the muzzle entry, the
// shots and the network are untouched, and every other soldier's laser (and this one in third person) is native.
constexpr unsigned kLaserRayVtable=0x17E2458,kLaserRay=0x6890A0,kLaserCastCall=0x68934C,kLaserCast=0x11A70B0;
constexpr std::size_t kLaserRaySlot=2,kLaserRayWeapon=0x8;
const unsigned char kLaserRayCode[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x78,0x18,0x55};
using LaserRayFn=void(__fastcall*)(void*,void*);
using LaserCastFn=void*(__fastcall*)(void*,void*,float*,float*,void*);
void* nextLaserRay=nullptr;     // slot 2 as it was (ChainVtableSlot writes it before the slot)
LaserCastFn nextLaserCast=nullptr;
thread_local const unsigned char* castLaser=nullptr;   // the attachment whose slot 2 runs on this thread

// Laser updates may run off the camera step's thread and use the same committed handoff as draws.
bool TakeRayView(int index,DrawSnap* out) noexcept {return TakeSnapshotOf(index,out);}

// The viewmodel's muzzle of `weapon` in the world, from the shot's own muzzle (its bone record, what the native ray
// started from) through the placement the gun is drawn with: one local view's weapon in hand in first person (two views
// holding it would be no single pose: false).
bool ViewmodelMuzzle(const unsigned char* weapon,M4* out) noexcept {
    const unsigned char* const model=weapon+kWeaponModel;
    int found=0;M4 placed=fpview::Identity();
    for(int i=0;i<kLocalViews;++i) {
        DrawSnap d;
        if(!TakeRayView(i,&d) || !d.on || d.riding)continue;
        const int hand=SnapHand(d,model);
        if(hand<0 || !d.viewOk[hand] || !d.placeWeaponOk[hand])continue;
        placed=fpview::Mul(d.placeWeapon[hand],d.camera);++found;
    }
    if(found!=1)return false;
    const unsigned char* const muzzle=edf::MuzzleAt(weapon,0);
    M4 world,root,inverse;
    if(!muzzle || !edf::MuzzleWorld(muzzle,nullptr,world.m) || !ShotRoot(model,&root) || !fpview::InverseAffine(root,&inverse))return false;
    *out=fpview::Mul(fpview::Mul(world,inverse),placed);
    return fpview::Finite(*out);
}

// The cast's start and end (x, y, z, w) moved onto the viewmodel's bore, its length kept. False: left as they are.
bool ViewmodelRay(const unsigned char* weapon,float* start,float* end) noexcept {
    M4 drawn;
    if(!ViewmodelMuzzle(weapon,&drawn))return false;
    const float d[3]={end[0]-start[0],end[1]-start[1],end[2]-start[2]};
    const float range=std::sqrt(d[0]*d[0]+d[1]*d[1]+d[2]*d[2]);
    float from[3],ahead[3];
    LaserStartOf(drawn,from);
    if(!(range>0.0f) || !std::isfinite(range) || !LaserEndOf(drawn,from,ahead) || !FinitePoint(from) || !FinitePoint(ahead))return false;
    for(int j=0;j<3;++j){end[j]=from[j]+(ahead[j]-from[j])*(range/kLaserBeam);start[j]=from[j];}
    return true;
}

void* __fastcall LaserCastHook(void* query,void* world,float* start,float* end,void* filter) {
    __try {
        const unsigned char* const laser=castLaser;
        const auto weapon=laser && Cfg().enabled && start && end ? At<const unsigned char*>(laser,kLaserRayWeapon) : nullptr;
        if(weapon)ViewmodelRay(weapon,start,end);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
    return nextLaserCast(query,world,start,end,filter);
}
void __fastcall LaserRayHook(void* laser,void* ctx) {
    const unsigned char* const before=castLaser;
    castLaser=static_cast<const unsigned char*>(laser);
    reinterpret_cast<LaserRayFn>(nextLaserRay)(laser,ctx);
    castLaser=before;
}

bool HookDrawOf(void** vt) noexcept {
    for(int i=0;i<hookedCount;++i)if(hooked[i].vtable==vt)return true;
    if(!vt || hookedCount>=static_cast<int>(sizeof(hooked)/sizeof(hooked[0])))return false;
    if(vt[kModelDrawSlot]!=image+kModelDraw)return false;   // another class's own draw: not this layout's
    void* next=nullptr;
    if(!edf::ChainVtableSlot(vt+kModelDrawSlot,reinterpret_cast<void*>(&DrawHook),&next))return false;
    hooked[hookedCount++]=Hooked{vt,reinterpret_cast<DrawFn>(next)};
    if(next!=image+kModelDraw)Log("FP model draw of vtable %p was patched already (%p): chained onto it",static_cast<void*>(vt),next);
    return true;
}
}  // namespace

// A depth run may cross only the original AnimationModel callback or
// our known first-person wrapper with its untouched native next target.
// Its base vtable is installed before any dynamically discovered model.
bool FirstPersonNativeAnimationDraw(const void* vtable) noexcept {
    if(vtable!=image+kModelVtable)return false;
    const auto draw=At<DrawFn>(vtable,kModelDrawSlot*sizeof(void*));
    const auto original=reinterpret_cast<DrawFn>(image+kModelDraw);
    return draw==original || (draw==&DrawHook && hooked[0].vtable==vtable && hooked[0].next==original);
}

// The attack beam uses the actual port, without the sight attachment's 2 cm offset.
// Match both the weapon and its lifetime before touching a render pose. A viewmodel
// gets exactly the transform its mesh got in this viewport, not the other player's.
static bool AttackMuzzleNow(const void* view,const unsigned char* weapon,const void* control,
                            unsigned index,float from[3],bool localView) noexcept {
    __try {
        if(!weapon || !control || !ModelOwnerIs(weapon+kWeaponModel,kWeaponModel,control))return false;
        const auto count=At<std::uint64_t>(weapon,edf::kMuzzleCount);
        if(!count || count>256)return false;
        unsigned char* inst=nullptr;
        M4 pose;
        if(!LaserMuzzle(weapon,&inst,&pose,index%count))return false;
        const DrawSnap& d=Snap();
        const int hand=localView && d.on && !d.riding ? SnapHand(d,weapon+kWeaponModel) : -1;
        if(hand>=0 && d.viewOk[hand]) {
            M4 t[2];
            if(!DrawTransforms(inst,Part::inHand,hand,DrawCamera(view),t))return false;
            pose=fpview::Mul(pose,t[0]);
        }
        if(!FinitePoint(pose.m+12))return false;
        std::memcpy(from,pose.m+12,12);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
bool ContinuousLaserMuzzle(const void* view,const unsigned char* weapon,const void* control,
                           unsigned index,float from[3]) noexcept {
    State* state=ViewState(view);
    if(!state)return AttackMuzzleNow(view,weapon,control,index,from,false);
    StateScope scope(state);
    const DrawSnapScope taken;
    return AttackMuzzleNow(view,weapon,control,index,from,static_cast<bool>(taken));
}

// Called by the outer camera hook after it has chosen this viewport's final view. Keep the underlying eye for
// its transition back to first person, while returning every render-side override to the native world model.
void FirstPersonCameraOverride(const void* camera,bool overridden) noexcept {
    State* const state=CameraState(camera);
    if(!state || state->overridden==overridden)return;
    StateScope scope(state);
    state->overridden=overridden;
    if(state->on) {
        if(overridden){
            PlaceAll(true);Rebatch(true);
            // The map raised its near plane before our camera step. Return that frame's value, rather than
            // replacing the map's precision with the viewmodel's close clip for its first frame.
            if(state->stepNearSet && At<float>(camera,kCamNear)==state->writtenNear)
                ViewWriteNear(const_cast<void*>(camera),state->stepNear);
            state->stepNearSet=false;
        }
        else if(!state->riding){
            Unbatch();
            if(ViewDepthReady() && Cfg().fpNear>0.0f){
                state->nearSet=true;
                ViewWriteNear(const_cast<void*>(camera),Cfg().fpNear);state->writtenNear=Cfg().fpNear;
            }
        }
    }
    ClearViews(static_cast<int>(state-states));
    Publish();
}

void ResetFirstPerson() noexcept { session.fetch_add(1,std::memory_order_release); }
namespace renderoffset {
bool Set(const void* vehicle,const float* move) noexcept {
    if(!drawOk || !vehicle || !move)return false;
    const auto* const owner=static_cast<const unsigned char*>(vehicle);
    if(!Readable(owner,kOffsetOwner+8) || !Readable(owner,kSelfCtrl+8))return false;
    const void* const model=owner+kOffsetOwner;
    const void* const ctrl=At<const void*>(owner,kSelfCtrl);
    if(!ctrl)return false;
    void** const vt=At<void**>(model,0);
    // Its class's slot 1 must be the chained draw (every AnimationModel's, InstallFirstPerson; another class's: hooked now).
    if(!HookDrawOf(vt))return false;
    static bool ownPoseTold=false;
    if(!HookTranslucentOf(vt) && !ownPoseTold){ownPoseTold=true;Log("FP render offset: the translucent draw of vtable %p not chained: its glass drawn unmoved",static_cast<void*>(vt));}
    if(At<unsigned char>(model,kTranslucentOwnPose) && !ownPoseTold) {
        ownPoseTold=true;Log("FP render offset: model %p draws its translucent parts from its own pose (+0x482): those drawn unmoved",model);
    }
    OffsetRow row{model,ctrl,{}};
    std::memcpy(row.move,move,sizeof row.move);
    AcquireSRWLockExclusive(&offsetLock);
    int at=-1;
    for(int i=0;i<offsetCount;++i)if(offsets[i].model==model){at=i;break;}
    if(at<0 && offsetCount<kOffsetsMost)at=offsetCount++;
    if(at>=0)offsets[at]=row;
    offsetLive.store(offsetCount,std::memory_order_release);
    ReleaseSRWLockExclusive(&offsetLock);
    return at>=0;
}
void Clear(const void* vehicle) noexcept {
    if(!vehicle)return;
    const void* const model=static_cast<const unsigned char*>(vehicle)+kOffsetOwner;
    AcquireSRWLockExclusive(&offsetLock);
    for(int i=0;i<offsetCount;++i)if(offsets[i].model==model){offsets[i]=offsets[--offsetCount];break;}
    offsetLive.store(offsetCount,std::memory_order_release);
    ReleaseSRWLockExclusive(&offsetLock);
}
void ClearAll() noexcept {
    AcquireSRWLockExclusive(&offsetLock);
    offsetCount=0;offsetLive.store(0,std::memory_order_release);
    ReleaseSRWLockExclusive(&offsetLock);
}
}  // namespace renderoffset
void FirstPersonShot(const unsigned char* weapon) noexcept {
    if(!camOk || !weapon)return;
    State* before=selected;
    __try { for(auto& state:states)if(state.on){selected=&state;Shot(weapon);} }
    __except(EXCEPTION_EXECUTE_HANDLER){}
    selected=before;
}

bool FirstPersonAimShot(unsigned char* weapon,unsigned muzzle,bool replay,FpShotAim* out) noexcept {
    out->rows=nullptr;
    if(!camOk || !shotSendOk || !weapon || replay)return false;
    State* before=selected;
    bool turned=false;
    __try {
        for(auto& state:states) {
            if(!state.on || state.overridden || state.riding || !state.aimOk || !state.human)continue;
            selected=&state;
            if(HandOfModel(weapon+kWeaponModel)<0)continue;   // this player's, in hand (a hidden one is not: an appeal)
            turned=AimShot(state.human,weapon,muzzle,out);
            break;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){out->rows=nullptr;turned=false;}
    selected=before;
    return turned;
}
void FirstPersonAimRestore(const FpShotAim& aim) noexcept {
    if(!aim.rows)return;
    __try { std::memcpy(aim.rows,aim.saved,sizeof(aim.saved)); } __except(EXCEPTION_EXECUTE_HANDLER){}
}

int LocalPlayers(unsigned char** out,int most) noexcept {
    int n=0;
    const ULONGLONG now=GetTickCount64();
    for(const auto& seen:localSeen) {
        if(!seen.human || now-seen.at>kLocalSeenMs || n>=most)continue;
        bool twice=false;
        for(int i=0;i<n;++i)twice=twice || out[i]==seen.human;
        if(!twice)out[n++]=seen.human;
    }
    return n;
}
const void* LocalViewPlayer(const void* view) noexcept {
    if(!view || !Readable(view,0x60))return nullptr;
    M4 native;std::memcpy(native.m,static_cast<const unsigned char*>(view)+0x20,64);
    const void* match=nullptr;
    for(int k=0;k<kLocalViews;++k) {
        ViewHistory v;
        if(!TakeViews(k,&v))continue;
        for(int i=0;i<kViewHistory;++i) {
            if(!v.sent[i])continue;
            float error=0;for(int j=0;j<16;++j)error+=std::fabs(native.m[j]-v.view[i].m[j]);
            if(!std::isfinite(error) || error>=0.1f)continue;
            if(match && match!=v.who[i])return nullptr;   // two players' cameras on one frame: neither's
            match=v.who[i];
        }
    }
    return match;
}

bool FirstPersonOn() noexcept { for(const auto& state:states)if(state.on)return true;return false; }
void FirstPersonInstrumentReadings(const instruments::Readings& readings,const unsigned char* human) noexcept {
    // Game thread (the HUD's vehicle snapshot): published at once, as the draws read only what is published.
    for(auto& state:states)if(state.on && state.riding && state.human==human) {
        state.instruments=readings;state.instrumentsReady=true;
        // The bank for the attitude indicator, from the seat's own frame (vc_eye_<seat>: rows left, up, ahead in the
        // world): right wing down positive. A flying vehicle's only, as its pitch.
        const float* m=state.ride.frame;
        state.instruments.value[instruments::roll]=readings.flight ? instruments::BankOf(m) : -1.0f;
        static ULONGLONG readingsLogAt=0;
        const ULONGLONG now=GetTickCount64();
        if(Cfg().debug && now-readingsLogAt>=2000) {
            readingsLogAt=now;
            Log("FP attitude readings: flight %d pitch %.1f deg, seat frame left.y %.3f up.y %.3f ahead.y %.3f -> roll %.1f deg",
                readings.flight,readings.value[instruments::pitch],m[1],m[5],m[9],state.instruments.value[instruments::roll]);
        }
        StateScope scope(&state);Publish();
    }
}
bool FirstPersonVehicleView(const void* vehicle,unsigned seat) noexcept {
    const Config& c=Cfg();
    if(!vehicle || !camOk || !drawOk || !c.enabled || !c.firstPerson || !c.fpVehicle || !toggled)return false;
    __try {
        auto v=static_cast<unsigned char*>(const_cast<void*>(vehicle));
        if(!Readable(v,kSeatCount+8) || v[kDead] || (v[0x18]&4) || seat>=SeatCount(v))return false;
        const auto vehicleCtrl=At<const unsigned char*>(v,kSelfCtrl);
        const auto station=SeatAt(v,seat);
        auto human=At<unsigned char*>(station,kSeatRider);
        const auto riderCtrl=At<const unsigned char*>(station,edf::kSeatRiderCtrl);
        if(!vehicleCtrl || !Readable(vehicleCtrl,edf::kCtrlUses+4) || At<std::int32_t>(vehicleCtrl,edf::kCtrlUses)<=0 ||
           !riderCtrl || !Readable(riderCtrl,edf::kCtrlUses+4) || At<std::int32_t>(riderCtrl,edf::kCtrlUses)<=0 ||
           !human || !Readable(human,kHumanVehicle+8) || At<const void*>(human,kSelfCtrl)!=riderCtrl ||
           !edf::IsPlayer(human) || human[kDead] || (human[0x18]&4) || HumanOnFoot(human) || At<const void*>(human,kHumanVehicle)!=v)return false;
        float eye[3];RideView ride{};
        return VehicleEye(human,eye,&ride) && ride.vehicle==v && ride.seat==static_cast<int>(seat);
    } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}

bool FirstPersonGunnerSight() noexcept {
    const Config& c=Cfg();
    return camOk && drawOk && c.enabled && c.firstPerson && c.fpVehicle && toggled;
}
bool FirstPersonHidesStockHud(const void* camera) noexcept {
    const auto state=CameraState(camera);
    return state && state->on && !state->overridden && state->riding && state->screens.n>0 && Cfg().fpHideStockHud;
}
bool FirstPersonScreens(CockpitScreens* out,const unsigned char* human) noexcept {
    for(const auto& state:states)if(state.on && !state.overridden && state.riding && state.screens.n && state.human==human){*out=state.screens;return true;}
    return false;
}

bool InstallFirstPerson() noexcept {
    if(!Matches(kCamStep,kCamStepCode,sizeof(kCamStepCode)) || !Matches(kModelDraw,kModelDrawCode,sizeof(kModelDrawCode))) {
        Log("FP off: native profile mismatch");
        return false;
    }
    void* next=nullptr;
    auto slot=reinterpret_cast<void**>(image+kCamVtable)+kCamStepSlot;
    camOk=edf::ChainVtableSlot(slot,reinterpret_cast<void*>(&CamStepHook),&next);
    VehicleLookSetReady(camOk);
    if(!camOk){Log("FP off: the camera step not chained");return false;}
    nextCamStep=reinterpret_cast<CamStepFn>(next);
    drawOk=HookDrawOf(reinterpret_cast<void**>(image+kModelVtable));
    if(!drawOk) {
        void* const held=reinterpret_cast<void**>(image+kModelVtable)[kModelDrawSlot];
        HMODULE owner=nullptr;
        wchar_t path[MAX_PATH]{};
        if(held!=image+kModelDraw &&
           GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                              static_cast<LPCWSTR>(held),&owner) && GetModuleFileNameW(owner,path,MAX_PATH)) {
            const wchar_t* name=wcsrchr(path,L'\\');
            _snprintf_s(drawOwner,sizeof(drawOwner),_TRUNCATE,"%ls",name ? name+1 : path);
        } else if(held!=image+kModelDraw) {
            _snprintf_s(drawOwner,sizeof(drawOwner),_TRUNCATE,"code at %p",held);
        }
        if(drawOwner[0])Log("FP off: the model draw (EDF+%X slot %zu) was replaced by %s, not chained: its first person, not ours",
                            kModelVtable,kModelDrawSlot,drawOwner);
    }
    bool changed=false;
    const bool cameraSubmitOk=RedirectCall(image+kCameraSubmitCall,image+kCameraSubmit,reinterpret_cast<void*>(&CameraSubmitHook),changed);
    drawOk=drawOk && cameraSubmitOk;
    const bool skinOk=Matches(kMeshDraw,kMeshDrawCode,sizeof(kMeshDrawCode)) &&
        RedirectCall(image+kMeshCall,image+kMeshDraw,reinterpret_cast<void*>(&MeshHook),changed);
    drawOk=drawOk && skinOk;
    const bool laserOk=Matches(kLaserDraw,kLaserDrawCode,sizeof(kLaserDrawCode)) &&
        edf::ChainVtableSlot(reinterpret_cast<void**>(image+kLaserDrawVtable)+1,reinterpret_cast<void*>(&LaserDrawHook),&nextLaserDraw);
    // The dot's ray (LaserCastHook): the cast's call redirected first (a passthrough until the slot names the attachment).
    nextLaserCast=reinterpret_cast<LaserCastFn>(image+kLaserCast);
    const bool rayOk=Matches(kLaserRay,kLaserRayCode,sizeof(kLaserRayCode)) &&
        RedirectCall(image+kLaserCastCall,image+kLaserCast,reinterpret_cast<void*>(&LaserCastHook),changed) &&
        edf::ChainVtableSlot(reinterpret_cast<void**>(image+kLaserRayVtable)+kLaserRaySlot,reinterpret_cast<void*>(&LaserRayHook),&nextLaserRay);
    const bool flashOk=RedirectCall(image+kFlashCall,image+kEffectCreate,reinterpret_cast<void*>(&FlashCreateHook),changed);
    // The kick's rounds (FirstPersonShot): the shot entry's hook, by its own check, whatever the heli profile.
    const bool shotOk=InstallShotEntry();
    shotSendOk=shotOk && InstallShotSend();
    placeOk=Matches(kUmbraPlace,kUmbraPlaceCode,sizeof(kUmbraPlaceCode));
    const bool lineOk=RedirectCall(image+kAimLineCall,image+kAimLineBuild,reinterpret_cast<void*>(&AimLineHook),changed);
    placeOk=placeOk && renderrecord::Install();
    if(placeOk) {
        renderrecord::Set(renderrecord::Slot::kFirstPerson,&RenderStart);
        renderrecord::SetProject(renderrecord::Slot::kFirstPerson,&FirstProjection);
    }
    const bool passOk=placeOk && RedirectCall(image+kPassEndCall,image+kPassEnd,reinterpret_cast<void*>(&PassEndHook),changed);
    if(passOk)mesh12::OpaqueEndInstalled();
    toggled=Cfg().firstPersonStart;
    Log("FP installed: camera=%d draw=%d flash=%d aim line=%d culling=%d pass=%d start=%d",camOk,drawOk,flashOk,lineOk,placeOk,passOk,toggled.load());
    Log("FP skin=%d laser=%d laser ray=%d shot entry=%d shot send=%d",skinOk,laserOk,rayOk,shotOk,shotSendOk);
    return drawOk;
}
}  // namespace crew
