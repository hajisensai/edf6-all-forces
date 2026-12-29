// The room / HQ support loadout menu's screen: room_ui.h. EDF.dll TimeDateStamp 0x678CCB46, RVAs; the RE is
// docs/re/room-ui-re.md (input, sub-screens, icons, layout) and docs/plans/feature-2026-10-12-room-loadout-menu.md 阶段 4.
//
// Each frame of HUiRoom::OnUpdate (slot EDF+0x180AC48) / HUiHQMain::OnUpdate (slot EDF+0x1804DE0), on the UI thread:
//   1. the toggle (keyboard VK + a pad combination read from the game's own pad table, room_ui_logic.h KeysDown /
//      PadBits) opens 整备 (armory.h) over the menu model (room_menu.h, loaded from the ini), and armory.h Frame steps
//      it. With AutoSortiePrep (the default) 整备 is the screen's own picture (armory.h SetHome): open from the screen's
//      first frame to its last, waiting while something of the game's is over it, and the screen's stock layout is never
//      drawn nor read. Without, it opens and closes over the stock menu;
//   2. while open (and after closing until the closing key is up) the screen's update runs on a copy of its ctx with
//      +8 (the effective UiInput*) null: the game's own "not the input owner" state (network, members, chat run on);
//   3. after it: the room's pre-sync ticked (room_sync.h); 整备 itself is painted by armory.cpp from the screen's Draw slot.
// The stock loadout page (lyt_HUiHQSoldierSelect.sgo, the weapon select under it) is made in three places only: the HQ
// layout's ButtonGotoSelectArmy (and split screen's ButtonGotoSelectArmy2P_1 / _2), HUiRoom::OnRequest_Equipment 0x8FC020
// and HUiLobby::OnRequest_Equip 0x8EC020. The buttons are taken off (HideStockEntries), the two handlers' registrations
// go to 整备 instead (RedirectEquip).
// 2026-11-24 (docs/plans/plan-2026-11-24-ui-rewrite.md 阶段 2): the loadout menu is the 整备 screen (armory.h), drawn by the
// plugin over the whole screen; the dialog chain (room_dialog_logic.h loadout pages) and the layout overlay are gone. This
// file keeps what the screen frame owns: the toggle, the native 整备 button, the input taken away while 整备 is up, the
// room's pre-sync.
// The closed page draws nothing of ours (2026-10-25: the entry line it used to draw sat in HUiMainFrame's guide band,
// over EDF6Coop's label): the entry is the native button.
// Nothing is patched unless every address checks out (REFUSED in the log: both screens as they are). The slots are read
// and chained, never assumed stock: EDF6Coop chains the room's too.
#include "keyconfig.h"
#include "room_ui.h"
#include "armory.h"
#include "room_dialog.h"
#include "pvp.h"
#include "room_pvp.h"
#include "outfit41.h"
#include "host_settings.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "campaign.h"
#include "hud.h"
#include "loadout_store.h"
#include "map.h"
#include "memory.h"
#include "online_authority.h"
#include "room_native.h"
#include "room_preview.h"
#include "room_share.h"
#include "room_coop_capability.h"
#include "room_sync.h"
#include "armory_tabs.h"
#include "ui_fit.h"
#include "room_ui_logic.h"
#include "support_call.h"
#include "support_config.h"
#include <atomic>
#include <climits>
#include <cstring>
#include <cwchar>
#include <iterator>

namespace crew {
namespace {
using namespace roomui;
namespace rm=roommenu;

// --- The game's side (EDF.dll 0x678CCB46; docs/re/room-ui-re.md, the 2026-10-12 RE in 阶段 4) ---
constexpr unsigned kRoomSlot=0x180AC48,kRoomUpdate=0x8FDFE0;   // HUiRoom vtable 0x180AC40 slot 1 (OnUpdate)
constexpr unsigned kHqSlot=0x1804DE0,kHqUpdate=0x89F740;       // HUiHQMain vtable 0x1804DD8 slot 1
// Their scalar deleting destructors (slot 5; (this, flags), bit 0: delete): the screen object's end. A new screen may be
// made at the address of the one that went: the identity is "the one whose destructor has not run", never the pointer.
constexpr unsigned kRoomGoneSlot=0x180AC68,kRoomGone=0x8F7510;  // calls ~HUiRoom 0x8F5950, then delete 0xCA0 bytes
constexpr unsigned kHqGoneSlot=0x1804E00,kHqGone=0x89F480;      // ~HUiHQMain inline, then delete 0x810 bytes
constexpr unsigned kGetInput=0x8DAD00;      // HUiBase::GetInput(this, ctx): ctx+8, nullptr while covered / in a transition
constexpr unsigned kFindIndex=0x839600;     // HUiLayout: (this, const std::wstring* name) -> the first index or -1
constexpr unsigned kComponentAt=0x839560;   // HUiLayout: (this, shared_ptr<ui::Component>* out, index), no cast
constexpr unsigned kTextAt=0x8859C0;        // HUiLayout: (this, shared_ptr<HUiTextField>* out, index), null if no TextField
constexpr unsigned kSetText=0x863690;       // HUiTextField::SetText(this, const wchar_t*): the literal text
constexpr unsigned kFind=0x839FD0;          // HUiLayout: (this, shared_ptr<ui::Component>* out, const std::wstring* name)
constexpr std::size_t kShown=0x1F8;         // a Component's shown flag (its constructor sets 1: 0x7E999C)
constexpr std::size_t kTextFont=0x228;      // HUiTextField: SetText returns at once while it is null (0x863690)
constexpr std::size_t kFontColour=0x2B0;    // HUiTextField: font colour RGBA float4 (0x8BC68C; drawn by 0x7F890C)
constexpr std::size_t kCtxSize=0x18,kCtxInput=0x8;
// The stock HQ appends menu buttons through this exact AddByName path; the new definition is not in layout_tree.
constexpr unsigned kCreateButton=0x8456D0,kScreenWeak=0x811FC0,kMakeClick=0x8FB930,kAddAction=0x7EAA40,kSetButtonText=0x7F8BB0;
constexpr unsigned kRoomActionTable=0x180AD10,kHqActionTable=0x1804E88;
constexpr unsigned kHqActionDestroy=0x89F3F0,kHqActionInvoke=0x89F690;
constexpr unsigned kEnableComponent=0x7EE280,kHasFocus=0x7EBDB0,kFocusComponent=0x7EB360;
constexpr std::size_t kComponentEnabled=0x70; // native nav's current state; +71 is the public setter's pending state
constexpr std::size_t kButtonLabel=0x220;   // HUiButton's native weak_ptr<ui::TextField> (0x83B96A / 0x83B97C)
constexpr const wchar_t* kNativeEntryName=L"vcLoad";
constexpr unsigned kPadTable=0x2136530;     // two slots of a pointer per pad channel (0x1188315)

struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
// The functions called, by their first bytes, and the instructions the offsets above come from.
const unsigned char kGetInputSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x83,0xB9,0xD8,0x00,0x00};
const unsigned char kFindIndexSig[]={0x40,0x53,0x48,0x83,0xEC,0x40,0x4C,0x8B,0xC2,0x48,0x8D,0x54,0x24,0x20,0xE8,0x1D};
const unsigned char kComponentAtSig[]={0x40,0x57,0x48,0x83,0xEC,0x30,0x48,0x8B,0xFA,0x48,0x8D,0x54,0x24,0x20,0xE8,0x8D};
const unsigned char kTextAtSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x30,0x48};
const unsigned char kSetTextSig[]={0x48,0x83,0xB9,0x28,0x02,0x00,0x00,0x00,0x74,0x11,0x48,0x85,0xD2,0x75,0x07,0x48};
const unsigned char kFindSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x40,0x48};
const unsigned char kFontColourSig[]={0x89,0x81,0xB0,0x02,0x00,0x00};                       // 0x8BC68C: mov [rcx+2B0h],eax
const unsigned char kFontDrawSig[]={0xF3,0x0F,0x10,0x9B,0xBC,0x02,0x00,0x00};               // 0x7F890C: movss xmm3,[rbx+2BCh]
const unsigned char kShowSig[]={0xC6,0x87,0xF8,0x01,0x00,0x00,0x01};                        // 0x7E999C: mov byte [rdi+1F8h],1
const Sig kDrawSigs[]={{kGetInput,kGetInputSig,sizeof(kGetInputSig)},{kFindIndex,kFindIndexSig,sizeof(kFindIndexSig)},
    {kComponentAt,kComponentAtSig,sizeof(kComponentAtSig)},{kTextAt,kTextAtSig,sizeof(kTextAtSig)},
    {kSetText,kSetTextSig,sizeof(kSetTextSig)},{kFind,kFindSig,sizeof(kFindSig)},{0x8BC68C,kFontColourSig,sizeof(kFontColourSig)},
    {0x7F890C,kFontDrawSig,sizeof(kFontDrawSig)},{0x7E999C,kShowSig,sizeof(kShowSig)}};
// These contracts are independent of the hotkey overlay: a refused native entry keeps the existing menu usable.
const unsigned char kCreateButtonSig[]={0x40,0x55,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x8D,0x6C};
const unsigned char kScreenWeakSig[]={0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x4C,0x8B,0x41,0x10,0x48,0x8B};
const unsigned char kMakeClickSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x6C,0x24,0x20,0x48,0x89,0x54,0x24,0x10,0x56};
const unsigned char kAddActionSig[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x48,0x83,0xEC,0x60,0x48,0x8B,0x05,0x05};
const unsigned char kSetButtonTextSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54,0x41,0x56};
const unsigned char kEnableComponentSig[]={0x88,0x51,0x71,0xC3};
const unsigned char kHasFocusSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x48,0x8B,0x89,0x88,0x00,0x00,0x00};
const unsigned char kFocusComponentSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x55,0x57,0x41,0x56,0x48,0x8D};
const unsigned char kFocusEnabledSig[]={0x41,0x80,0x79,0x70,0x00}; // 0x7F02D9: native next-focus candidate eligibility
const unsigned char kButtonLabelControlSig[]={0x4C,0x8B,0x81,0x28,0x02,0x00,0x00};
const unsigned char kButtonLabelObjectSig[]={0x48,0x8B,0xB9,0x20,0x02,0x00,0x00};
const unsigned char kClickInvokeSig[]={0x48,0x63,0x4D,0x20,0x49,0x8B,0xD6,0x48,0x03,0xCE,0xFF,0x55,0x18};
const unsigned char kHqActionDestroySig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x8B,0xFA,0x48,0x8B,0x49,0x10};
const unsigned char kHqActionInvokeSig[]={0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x41,0x56,0x48,0x83,0xEC,0x30};
const Sig kNativeMenuSigs[]={{kCreateButton,kCreateButtonSig,sizeof(kCreateButtonSig)},
    {kScreenWeak,kScreenWeakSig,sizeof(kScreenWeakSig)},{kMakeClick,kMakeClickSig,sizeof(kMakeClickSig)},
    {kAddAction,kAddActionSig,sizeof(kAddActionSig)},
    {kSetButtonText,kSetButtonTextSig,sizeof(kSetButtonTextSig)},
    {kEnableComponent,kEnableComponentSig,sizeof(kEnableComponentSig)},{kHasFocus,kHasFocusSig,sizeof(kHasFocusSig)},
    {kFocusComponent,kFocusComponentSig,sizeof(kFocusComponentSig)},{0x7F02D9,kFocusEnabledSig,sizeof(kFocusEnabledSig)},
    {0x83B96A,kButtonLabelControlSig,sizeof(kButtonLabelControlSig)},
    {0x83B97C,kButtonLabelObjectSig,sizeof(kButtonLabelObjectSig)},{0x8F8AC9,kClickInvokeSig,sizeof(kClickInvokeSig)},
    {0x89F719,kClickInvokeSig,sizeof(kClickInvokeSig)},{kHqActionDestroy,kHqActionDestroySig,sizeof(kHqActionDestroySig)},
    {kHqActionInvoke,kHqActionInvokeSig,sizeof(kHqActionInvokeSig)}};
// The screens' own OnUpdates (whatever their slots hold now, these are what the game put there).
const unsigned char kRoomUpdateSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56};
// push rbx; sub rsp,30h; mov rbx,rcx; call 0x84B490 (HUiLayout's update: focus, cancel, buttons)
const unsigned char kHqUpdateSig[]={0x40,0x53,0x48,0x83,0xEC,0x30,0x48,0x8B,0xD9,0xE8,0x42,0xBD,0xFA,0xFF,0x48,0x8D};
// HUiRoom's deleting destructor: mov ebx,edx; mov rdi,rcx; call ~HUiRoom (0x8F5950); test bl,1; je; mov edx,0CA0h.
const unsigned char kRoomGoneSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0xDA,0x48,0x8B,0xF9,0xE8,0x2C,0xE4,0xFF,
    0xFF,0xF6,0xC3,0x01,0x74,0x0D,0xBA,0xA0,0x0C,0x00,0x00};
// ~HUiRoom's first store: lea rax,[HUiRoom's vtable 0x180AC40]; mov [rcx],rax (0x8F5962).
const unsigned char kRoomDtorSig[]={0x48,0x8D,0x05,0xD7,0x52,0xF1,0x00,0x48,0x89,0x01};
// HUiHQMain's deleting destructor: lea rax,[its vtable 0x1804DD8]; ...; mov [rcx],rax; mov ebp,edx (0x89F480).
const unsigned char kHqGoneSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x48,0x83,0xEC,0x20,0x48,0x8D,0x05,0x47,0x59,0xF6,0x00,0x48,0x89,
    0x7C,0x24,0x38,0x48,0x89,0x01,0x8B,0xEA};
const Sig kScreenSigs[]={{kRoomUpdate,kRoomUpdateSig,sizeof(kRoomUpdateSig)},{kHqUpdate,kHqUpdateSig,sizeof(kHqUpdateSig)},
    {kRoomGone,kRoomGoneSig,sizeof(kRoomGoneSig)},{0x8F5962,kRoomDtorSig,sizeof(kRoomDtorSig)},{kHqGone,kHqGoneSig,sizeof(kHqGoneSig)}};
// The pad table: its channel writer 0x1182A00 (+48h value, +4Ch held, +4Dh = 0); the loop's base (0x1188315: lea r13,
// [0x2136530]); A and B from wButtons bits 12 / 13 into channels +70h / +78h (0x1188A4D).
const unsigned char kPadWriterSig[]={0xF3,0x0F,0x11,0x49,0x48,0x44,0x88,0x41,0x4C,0xC6,0x41,0x4D,0x00,0xC3};
const unsigned char kPadBaseSig[]={0x4C,0x8D,0x2D,0x14,0xE2,0xFA,0x00};
const unsigned char kPadAbSig[]={0x0F,0xB7,0x44,0x24,0x64,0x66,0xC1,0xE8,0x0C,0x24,0x01,0x74,0x05,0x0F,0x28,0xCF,0xEB,0x03,0x0F,0x28,
    0xCE,0x4A,0x8B,0x4C,0x2B,0x70,0x44,0x0F,0xB6,0xC0,0xE8,0x90,0x9F,0xFF,0xFF,0x0F,0xB7,0x44,0x24,0x64,0x66,0xC1,0xE8,0x0D,0x24,
    0x01,0x74,0x05,0x0F,0x28,0xCF,0xEB,0x03,0x0F,0x28,0xCE,0x4A,0x8B,0x4C,0x2B,0x78};
const Sig kPadSigs[]={{0x1182A00,kPadWriterSig,sizeof(kPadWriterSig)},{0x1188315,kPadBaseSig,sizeof(kPadBaseSig)},
    {0x1188A4D,kPadAbSig,sizeof(kPadAbSig)}};
// The HQ's own mission select opened by itself (docs/re/worldmap-hq-open-re.md §5.1): the HQ's ButtonGotoSelectMission
// "pressed" the way the stock HUiLayout action ButtonApply (0x84EB40, the action table 0x847990 names it at 0x848247)
// presses a button, by calling ButtonApply itself: (window, Callback* info), info's slot 0 giving {Component*, control}
// (0x84EB6F); it casts that to HUiButton (__RTDynamicCast 0x84EBA3), returns unless it has a "Click" action (HasAction
// 0x84EC0A), reads the button's name from the window's id map (0x83A0C0(window, button+0x110)), writes the id into the
// button's HuiCallbackInfo (+0x2B0 = +0x110, 0x84EC32), appends "/" and the name to the window's action path (+0x6B0),
// fires "Click" with {ResultImpl<HuiCallbackInfo> 0x17FE090, button+0x2B0} (FireAction 0x7EAB90, 0x84ED79) and puts
// the path back: the button's own CallWindow (sgo_path lyt_HUiHQMissionSelect.sgo, result ReceiveResult, hide 1) runs as
// when the player confirms it. The cast is checked first here (ButtonApply calls HasAction on a failed cast's null).
constexpr unsigned kButtonApply=0x84EB40;
constexpr unsigned kHasAction=0x7EA8D0;     // Component::HasAction(this, const wchar_t* event) -> bool
constexpr unsigned kDynamicCast=0x12DA7AA;  // the __RTDynamicCast import thunk ButtonApply calls
constexpr unsigned kComponentType=0x2062F00,kButtonType=0x2062F50;   // TypeDescriptors .?AVComponent@ui@@ / .?AVHUiButton@ui@@
const unsigned char kButtonApplySig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x54,0x41,0x56,0x41,0x57,
    0x48,0x8D,0x6C,0x24,0xC9};
// 0x848247: lea rax,[ButtonApply] in the action table (the name it is registered under follows).
const unsigned char kButtonApplyNamedSig[]={0x48,0x8D,0x05,0xF2,0x68,0x00,0x00};
// 0x84EB6F: mov rax,[rdx]; mov rcx,rdx; call [rax]; mov rbx,[rax+8]: info's slot 0, a {object, control} pair.
const unsigned char kApplyTargetSig[]={0x48,0x8B,0x02,0x48,0x8B,0xCA,0xFF,0x10,0x48,0x8B,0x58,0x08};
// 0x84EB90: lea r9,[HUiButton's type]; lea r8,[Component's]; xor edx,edx; mov rcx,[rax]; call __RTDynamicCast.
const unsigned char kApplyCastSig[]={0x4C,0x8D,0x0D,0xB9,0x43,0x81,0x01,0x4C,0x8D,0x05,0x62,0x43,0x81,0x01,0x33,0xD2,0x48,0x8B,0x08,
    0xE8,0x02,0xBC,0xA8,0x00};
// 0x84EC00: lea rdx,[L"Click" 0x17FE020]; mov rcx,rdi; call HasAction; test al,al; je out.
const unsigned char kApplyHasClickSig[]={0x48,0x8D,0x15,0x19,0xF4,0xFA,0x00,0x48,0x8B,0xCF,0xE8,0xC1,0xBC,0xF9,0xFF,0x84,0xC0,0x0F,0x84,
    0x13,0x02,0x00,0x00};
// 0x84EC17: mov edx,[rdi+110h]; mov rcx,r14; call 0x83A0C0; lea r15,[rdi+2B0h]; mov edx,[rdi+110h]; mov [r15],edx.
const unsigned char kApplyNameSig[]={0x8B,0x97,0x10,0x01,0x00,0x00,0x49,0x8B,0xCE,0xE8,0x9B,0xB4,0xFE,0xFF,0x4C,0x8D,0xBF,0xB0,0x02,0x00,
    0x00,0x8B,0x97,0x10,0x01,0x00,0x00,0x41,0x89,0x17};
// 0x84ED5C: lea rax,[0x17FE090]; mov [rbp-49h],rax; mov [rbp-41h],r15; lea r8,[rbp-49h]; lea rdx,[L"Click"]; mov rcx,rdi;
// call FireAction 0x7EAB90.
const unsigned char kApplyFireSig[]={0x48,0x8D,0x05,0x2D,0xF3,0xFA,0x00,0x48,0x89,0x45,0xB7,0x4C,0x89,0x7D,0xBF,0x4C,0x8D,0x45,0xB7,
    0x48,0x8D,0x15,0xAA,0xF2,0xFA,0x00,0x48,0x8B,0xCF,0xE8,0x12,0xBE,0xF9,0xFF};
const unsigned char kFireActionSig[]={0x48,0x89,0x5C,0x24,0x20,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57};
const unsigned char kHasActionSig[]={0x40,0x53,0x56,0x48,0x83,0xEC,0x68,0x48,0x8B,0x05,0x7A,0x47,0x80,0x01,0x48,0x33};
const unsigned char kDynamicCastSig[]={0xFF,0x25,0xE8,0xB8,0x47,0x00};   // jmp [__RTDynamicCast's import]
const unsigned char kComponentTypeSig[]={0x2E,0x3F,0x41,0x56,0x43,0x6F,0x6D,0x70,0x6F,0x6E,0x65,0x6E,0x74,0x40,0x75,0x69,0x40,0x40,0x00};
const unsigned char kButtonTypeSig[]={0x2E,0x3F,0x41,0x56,0x48,0x55,0x69,0x42,0x75,0x74,0x74,0x6F,0x6E,0x40,0x75,0x69,0x40,0x40,0x00};
const Sig kAutoMissionSigs[]={{kButtonApply,kButtonApplySig,sizeof(kButtonApplySig)},{0x848247,kButtonApplyNamedSig,sizeof(kButtonApplyNamedSig)},
    {0x84EB6F,kApplyTargetSig,sizeof(kApplyTargetSig)},{0x84EB90,kApplyCastSig,sizeof(kApplyCastSig)},
    {0x84EC00,kApplyHasClickSig,sizeof(kApplyHasClickSig)},{0x84EC17,kApplyNameSig,sizeof(kApplyNameSig)},
    {0x84ED5C,kApplyFireSig,sizeof(kApplyFireSig)},{0x7EAB90,kFireActionSig,sizeof(kFireActionSig)},
    {kHasAction,kHasActionSig,sizeof(kHasActionSig)},{kDynamicCast,kDynamicCastSig,sizeof(kDynamicCastSig)},
    {0x2062F10,kComponentTypeSig,sizeof(kComponentTypeSig)},{0x2062F60,kButtonTypeSig,sizeof(kButtonTypeSig)}};

// --- Game objects (MSVC std::shared_ptr / weak_ptr / string as EDF.dll builds them) ---
struct ControlBlock { void** vtable; volatile long uses,weaks; };
struct Shared { void* object; ControlBlock* control; };
void Release(Shared& p) noexcept {
    ControlBlock* const c=p.control;
    p=Shared{};
    if(c && InterlockedDecrement(&c->uses)==0) {
        reinterpret_cast<void(__fastcall*)(ControlBlock*)>(c->vtable[0])(c);          // _Destroy
        if(InterlockedDecrement(&c->weaks)==0)reinterpret_cast<void(__fastcall*)(ControlBlock*)>(c->vtable[1])(c);   // _Delete_this
    }
}
Shared LockButtonLabel(const void* button) noexcept {
    const auto& weak=*reinterpret_cast<const Shared*>(static_cast<const unsigned char*>(button)+kButtonLabel);
    if(!weak.object || !weak.control)return {};
    // The button already owns a typed weak_ptr<ui::TextField>. The layout-cast helper rejects this base type.
    volatile LONG* const uses=&weak.control->uses;
    LONG count=InterlockedCompareExchange(uses,0,0);
    while(count>0 && count<LONG_MAX) {
        const LONG observed=InterlockedCompareExchange(uses,count+1,count);
        if(observed==count)return weak;
        count=observed;
    }
    return {};
}
// std::wstring: at most 7 characters in place, else a pointer (capacity > 7: the callees only read it).
struct WideString { union { wchar_t text[8]; const wchar_t* ptr; }; std::uint64_t size,capacity; };
WideString Wide(const wchar_t* s) noexcept {
    WideString w{};
    w.size=std::wcslen(s);
    if(w.size<=7){std::memcpy(w.text,s,w.size*sizeof(wchar_t));w.capacity=7;}
    else{w.ptr=s;w.capacity=w.size;}
    return w;
}

using UpdateFn=std::uint64_t(__fastcall*)(unsigned char*,void*);
using GoneFn=void*(__fastcall*)(unsigned char*,unsigned);
using GetInputFn=void*(__fastcall*)(unsigned char*,void*);
using FindIndexFn=int(__fastcall*)(unsigned char*,const WideString*);
using AtFn=Shared*(__fastcall*)(unsigned char*,Shared*,int);
using SetTextFn=void(__fastcall*)(void*,const wchar_t*);
using FindFn=Shared*(__fastcall*)(unsigned char*,Shared*,const WideString*);
using CreateButtonFn=Shared*(__fastcall*)(unsigned char*,Shared*,Shared*,const wchar_t*);
using ScreenWeakFn=Shared*(__fastcall*)(unsigned char*,Shared*);
using NativeClickFn=void(__fastcall*)(unsigned char*,void*);
struct MemberClick { NativeClickFn call; std::int32_t adjust; std::uint32_t padding; };
static_assert(sizeof(MemberClick)==16,"the native callback copies one MSVC member function pointer");
using MakeClickFn=Shared*(__fastcall*)(Shared*,Shared*,const MemberClick*);
using AddActionFn=void(__fastcall*)(void*,const wchar_t*,const Shared*);
using SetButtonTextFn=void(__fastcall*)(void*,const wchar_t*,const void*);
using EnableComponentFn=void(__fastcall*)(void*,bool);
using HasFocusFn=bool(__fastcall*)(void*);
using FocusComponentFn=void(__fastcall*)(void*,bool);
using DynamicCastFn=void*(__cdecl*)(void*,long,void*,void*,int);
using HasActionFn=bool(__fastcall*)(void*,const wchar_t*);
// ButtonApply's info: a ui::Callback whose slot 0 gives the {Component*, control} it presses (it takes and drops one use).
struct ApplyInfo { void* const* vtable; Shared* target; };
using ButtonApplyFn=void(__fastcall*)(unsigned char*,ApplyInfo*);

struct Screen { const char* name; unsigned slot,stock,goneSlot,goneStock; bool room; UpdateFn next; GoneFn gone; bool ok; };
constexpr unsigned kLobbySlot=0x1809B90,kLobbyUpdate=0x8ECBB0,kLobbyGoneSlot=0x1809BB0,kLobbyGone=0x8E7780;   // HUiLobby vtable 0x1809B88
Screen screens[3]={{"room",kRoomSlot,kRoomUpdate,kRoomGoneSlot,kRoomGone,true,nullptr,nullptr,false},
                   {"hq",kHqSlot,kHqUpdate,kHqGoneSlot,kHqGone,false,nullptr,nullptr,false},
                   {"lobby",kLobbySlot,kLobbyUpdate,kLobbyGoneSlot,kLobbyGone,false,nullptr,nullptr,false}};
bool nativeEntryOk=false;
bool previewOk=false;   // room_preview.h InstallPreviewHooks: the 整备 pages' 3D viewport
bool pressOk=false;         // kAutoMissionSigs checked (the stock ButtonApply press: 整备's 任务 tab opens the world map)
bool padOk=false;   // the game's pad table checked (else the keyboard alone)

// What was last written into the screen's texts (re-laid only when it changes): the native button's description,
// written afresh each time the button takes the focus (NativeEntryFocused forgets its key).
enum Slot : int { kSlotNativeDesc, kSlotCount };
struct Written {
    std::uint64_t key[kSlotCount];     // texts and shown flags: Hash
};

// --- The menu's state: the UI thread's alone ---
struct State {
    unsigned char* self=nullptr;   // the screen object the menu belongs to now
    bool room=false;
    rm::Menu menu{};
    rm::Keys held{};
    NativeEntry nativeEntry{};
    Shared nativeButton{};
    const wchar_t* nativeLabel=nullptr;
    bool nativeFocused=false;
    bool stockHidden=false;        // the stock class / weapon select entries hidden on this screen (logged once)
    Gate gate{};
    bool previewShown=false;
    roompreview::PreviewSpec previewSpec{};   // what was asked of the preview last (asked again only on a change)
    roompreview::SquadSpec squad{};           // the squad side by side asked last (count 0: none)
    bool placed=false;                        // SetViewPlacement in force (the 整备 viewport)
    roompreview::ViewRect placedRect{};
    roompreview::ViewCamera placedView{};
    Switches switches{};
    Written written{};
    bool armoryTake=false;         // armory.h Frame this frame: 整备 open, or its closing key still held
};
State st;
// MissionStart (room_ui.h ResetRoomUi) asks; the next screen frame (the UI thread: room_sync.h's and room_preview.h's
// contract) does it.
std::atomic<bool> resetAsked{false};
// The screen object the menu follows (st.self, published for the destructor hooks, whatever thread runs them) and whether
// its destructor has run since: the next frame forgets it even when the new screen sits at the same address.
std::atomic<unsigned char*> followed{nullptr};
std::atomic<bool> followedGone{false};
// The objects the menu left for a newer one while they still run (room_ui_logic.h ScreenTrack), and how many of their
// frames were passed through since the last retirement (logged when one ends: the next run's evidence of the overlap).
ScreenTrack track;
std::atomic<int> staleFrames{0};
// The thread the screens' frames run on (the UI thread): a destructor hook running there may touch the menu's state.
std::atomic<DWORD> uiThread{0};

// --- Input ---
bool KeyDown(int vk) noexcept { return vk>0 && (edf::AsyncKey(vk)&0x8000)!=0; }
int ArmoryHotkey() noexcept {
    const int key=Cfg().roomLoadoutKey;
    return key==VK_F2 && GetModuleHandleW(L"EDF6Coop.dll") ? 0 : key;
}
bool Foreground() noexcept {
    const HWND w=edf::ForegroundWindow();
    DWORD pid=0;
    if(w)GetWindowThreadProcessId(w,&pid);
    return pid==GetCurrentProcessId();
}
Raw ReadRaw() noexcept {
    Raw r;
    r.foreground=Foreground() && !MapHoldsKeys();   // the map never opens over the room / HQ: the rule every key reader keeps
    if(!r.foreground)return r;
    r.toggleKey=KeyDown(ArmoryHotkey());
    r.up=KeyDown(VK_UP);r.down=KeyDown(VK_DOWN);r.left=KeyDown(VK_LEFT);r.right=KeyDown(VK_RIGHT);
    r.enter=KeyDown(VK_RETURN);r.escape=KeyDown(VK_ESCAPE);r.insert=KeyDown(VK_INSERT);r.del=KeyDown(VK_DELETE);
    r.home=KeyDown(VK_HOME);
    r.padOk=padOk;
    if(padOk)__try {
        r.pad=PadBits([](int slot,std::uint32_t offset) -> const unsigned char* {
            return *reinterpret_cast<const unsigned char* const*>(image+kPadTable+slot*kPadSlotSize+offset);
        });
    } __except(EXCEPTION_EXECUTE_HANDLER){ r.padOk=false;r.pad=0; }
    return r;
}
void ToggleName(wchar_t* out,int size) noexcept {
    const int vk=ArmoryHotkey();
    out[0]=0;
    if(vk>=VK_F1 && vk<=VK_F24)_snwprintf_s(out,static_cast<std::size_t>(size),_TRUNCATE,L"F%d",vk-VK_F1+1);
    else if(vk>0) {
        const UINT scan=MapVirtualKeyW(static_cast<UINT>(vk),MAPVK_VK_TO_VSC);
        if(!scan || GetKeyNameTextW(static_cast<LONG>(scan<<16),out,size)<=0)_snwprintf_s(out,static_cast<std::size_t>(size),_TRUNCATE,L"0x%X",vk);
    }
    wchar_t pad[96];
    const auto combo=static_cast<std::uint16_t>(Cfg().roomLoadoutButton);
    PadComboName(PadToggleAvailable(padOk,combo) ? combo : 0,pad,std::size(pad));
    if(pad[0]){const std::size_t used=std::wcslen(out);_snwprintf_s(out+used,static_cast<std::size_t>(size)-used,_TRUNCATE,L"%ls%ls",used ? L" / " : L"",pad);}
}

// --- Reading the ini (room_menu.h IniRead) ---
std::size_t IniRead(void*,const wchar_t* key,wchar_t* out,std::size_t capacity) noexcept {
    const wchar_t* path=ConfigPath();
    if(!out || !capacity)return 0;
    out[0]=0;
    if(!path || !*path)return 0;
    return GetPrivateProfileStringW(L"VehicleCrew",key,L"",out,static_cast<DWORD>(capacity),path);
}

// --- The preview ---
void HidePreview() noexcept {
    if(st.placed){roompreview::ClearViewPlacement();st.placed=false;}
    if(!st.previewShown)return;
    roompreview::HidePreview();   // the squad with it
    st.previewShown=false;st.squad.count=0;
}
bool SameSpec(const roompreview::PreviewSpec& a,const roompreview::PreviewSpec& b) noexcept {
    return a.kind==b.kind && a.leader==b.leader && a.body==b.body && a.look.primary==b.look.primary &&
           a.look.secondary==b.look.secondary && a.look.pack==b.look.pack && rm::SameVehicle(a.load,b.load);
}
bool SameSquad(const roompreview::SquadSpec& a,const roompreview::SquadSpec& b) noexcept {
    if(a.count!=b.count)return false;
    for(int i=0;i<a.count && i<roompreview::kSquadMost;++i)if(!SameSpec(a.soldier[i],b.soldier[i]))return false;
    return true;
}
bool SameView(const roompreview::ViewRect& r,const roompreview::ViewCamera& c,const roompreview::ViewRect& r2,
              const roompreview::ViewCamera& c2) noexcept {
    return r.x==r2.x && r.y==r2.y && r.w==r2.w && r.h==r2.h && c.yaw==c2.yaw && c.pitch==c2.pitch &&
           c.distance==c2.distance && c.lift==c2.lift && c.followStand==c2.followStand;
}
// Each frame's end: the 整备 page's 3D viewport (armory.h PreviewWanted) shown and placed, else nothing of ours. The
// one caller of SetViewPlacement / ClearViewPlacement (the weapons page's player model and the support pages' units
// share the one view: a second owner would clear the other's placement on a tab change).
void DrivePreview() noexcept {
    roompreview::PreviewSpec spec{};
    roompreview::ViewRect rect{};
    roompreview::ViewCamera view{};
    bool own=false;
    static roompreview::SquadSpec squad;   // big for the stack's taste; one caller, the frame's
    if(!previewOk || !armoryui::PreviewWanted(&spec,&rect,&view,&own,&squad)) {
        HidePreview();
        roompreview::TickPreview(false);
        return;
    }
    if(own) {
        // the player's own model (the weapons page): no override; its weapons come by ShowPlayerWeapon (msg 4)
        if(st.previewShown){roompreview::HidePreview();st.previewShown=false;st.squad.count=0;}
    } else {
        if(!st.previewShown || !SameSpec(spec,st.previewSpec)) {
            roompreview::ShowPreview(spec);st.previewSpec=spec;st.previewShown=true;
        }
        // the squad side by side: asked after ShowPreview (soldier 0 is its), again only on a change
        if(!SameSquad(squad,st.squad)) {
            if(squad.count>=2)roompreview::ShowSquad(squad);
            else roompreview::HideSquad();
            st.squad=squad;
        }
    }
    if(!st.placed || !SameView(rect,view,st.placedRect,st.placedView)) {
        // 整备 keeps 16:9 in the screen (ui_fit.h Fit); the view takes the rect in the stretched space
        const float aspect=roompreview::ScreenAspectNow();
        const uifit::Pt a=uifit::ToStretched(rect.x,rect.y,aspect),b=uifit::ToStretched(rect.x+rect.w,rect.y+rect.h,aspect);
        roompreview::SetViewPlacement(roompreview::ViewRect{a.x,a.y,b.x-a.x,b.y-a.y},view);
        st.placedRect=rect;st.placedView=view;st.placed=true;
    }
    roompreview::TickPreview(!own);
}
// --- The menu's actions ---
void Opened() noexcept {
    const int count=SupportCallCount();
    const auto specs=count>0 ? CatalogUnits(count,&SupportCallKey,&SupportCallSeats,&SupportCallName) : DefaultUnits();
    rm::Load(st.menu,specs.data(),static_cast<int>(specs.size()),&IniRead,nullptr);
    st.menu.pageRows=kRows;
    int refused=0;
    for(int i=0;i<st.menu.unitCount;++i)refused+=st.menu.unit[i].refused+st.menu.unit[i].crewRefused;
    Log("ROOMUI support units read: %d (%d values the parsers refused, shown as the default)",st.menu.unitCount,refused);
}
// --- The screen object changed (another room, the HQ, a new instance, one ended by its destructor): its menu goes ---
// The old object is never touched (it may be gone): nothing drawn is taken back from it.
// MissionStart drops mission/menu state but does not prove the native room object died: online rooms can be retained.
// Keep its native button/action identity until Follow observes a different object or its chained destructor.
void ForgetMenu() noexcept {
    armoryui::Forget();st.armoryTake=false;
    HidePreview();
    if(LeaveOnForget(st.switches))roomsync::LeaveRoomSync();
    NativeEntryInput(st.nativeEntry,false);
    st.gate=Gate{};
}
void Forget() noexcept {
    ForgetMenu();
    Release(st.nativeButton);
    st.self=nullptr;st.nativeEntry=NativeEntry{};st.nativeLabel=nullptr;st.nativeFocused=false;st.stockHidden=false;
    followed.store(nullptr);
    followedGone.store(false);
}
// True: `self` is the screen followed (its frame runs the menu); false: one the menu left for a newer object, still
// running (the old HQ through its close after a pack switch): its frame passes straight through.
bool Follow(unsigned char* self,bool room) noexcept {
    if(followedGone.exchange(false) && st.self) {
        Log("ROOMUI screen %p (%s) ended (its destructor ran): forgotten",st.self,st.room ? "room" : "HQ");
        Forget();
        ClearRetired(track);   // an older object still alive is the screen now
    }
    switch(TrackScreen(track,st.self,self)) {
    case Track::Same: return true;
    case Track::Stale:
        staleFrames.fetch_add(1);
        return false;
    case Track::Replaced:
        Log("ROOMUI screen %p (%s) replaced by %p (%s): the old one's frames pass through until it ends",
            st.self,st.room ? "room" : "HQ",self,room ? "room" : "HQ");
        staleFrames.store(0);
        break;
    case Track::First: break;
    }
    Forget();
    st.self=self;st.room=room;
    followed.store(self);
    return true;
}
// A screen's destructor: the one followed is marked gone (the next frame forgets it): the menu's state is the UI
// thread's.
void NoteGone(unsigned char* self) noexcept {
    if(self && Unretire(track,self))
        Log("ROOMUI screen %p ended after it was replaced (%d of its frames passed through)",self,staleFrames.exchange(0));
    if(!self || followed.load()!=self)return;
    followedGone.store(true);
    if(GetCurrentThreadId()!=uiThread.load())return;
    Release(st.nativeButton);
}

// --- Drawing ---
std::uint64_t Hash(const wchar_t* text,std::uint32_t colour,bool shown) noexcept {
    std::uint64_t h=0xCBF29CE484222325ull;
    const auto mix=[&](std::uint64_t v){h^=v;h*=0x100000001B3ull;};
    for(const wchar_t* t=text ? text : L"";*t;++t)mix(static_cast<std::uint64_t>(*t));
    mix(colour);mix(shown ? 0x5A : 0xA5);
    return h;
}
// True (and remembered) when `key` is not what slot `i` was last given.
bool Changed(int i,std::uint64_t key) noexcept {
    if(st.written.key[i]==key)return false;
    st.written.key[i]=key;
    return true;
}

// The component `name` (a reference held: Release it).
Shared Find(unsigned char* self,const wchar_t* name) noexcept {
    Shared s{};
    const WideString n=Wide(name);
    __try { reinterpret_cast<FindFn>(image+kFind)(self,&s,&n); } __except(EXCEPTION_EXECUTE_HANDLER){ s=Shared{}; }
    return s;
}
void Show(void* component,bool shown) noexcept {
    __try { static_cast<unsigned char*>(component)[kShown]=shown ? 1 : 0; } __except(EXCEPTION_EXECUTE_HANDLER){}
}
// Called by the game's own weak-screen member callback, after native Button mouse/keyboard/pad activation.
// Only queue here: changing the preview/menu while Component::Click is traversing its action list would be reentrant.
void __fastcall NativeEntryClicked(unsigned char* self,void*) noexcept {
    const bool current=self==st.self && followed.load()==self && !followedGone.load() &&
                       Cfg().enabled && Cfg().roomLoadout;
    NativeEntryClick(st.nativeEntry,current);
}
void __fastcall NativeEntryFocused(unsigned char* self,void*) noexcept {
    if(self==st.self && followed.load()==self && !followedGone.load()) {
        st.nativeFocused=true;
        st.written.key[kSlotNativeDesc]=~0ull;
    }
}
void __fastcall NativeEntryUnfocused(unsigned char* self,void*) noexcept {
    if(self==st.self && followed.load()==self && !followedGone.load())st.nativeFocused=false;
}
bool BindNativeEntryAction(unsigned char* self,void* button,const wchar_t* event,NativeClickFn callback) noexcept {
    Shared weak{},action{};
    reinterpret_cast<ScreenWeakFn>(image+kScreenWeak)(self,&weak);
    if(!weak.control)return false;
    const MemberClick member{callback,0,0};
    reinterpret_cast<MakeClickFn>(image+kMakeClick)(&action,&weak,&member); // consumes weak, owns native weak lifetime
    bool bound=action.object && action.control;
    if(bound && !st.room) {
        // The native specializations share the weak reference and member pointer layout.
        // Install the HQ dispatcher on this action before registration so it can weak-lock HUiHQMain.
        auto& table=*static_cast<const void**>(action.object);
        bound=table==image+kRoomActionTable;
        if(bound)table=image+kHqActionTable;
    }
    if(bound)reinterpret_cast<AddActionFn>(image+kAddAction)(button,event,&action); // copies, does not consume
    Release(action);
    return bound;
}
void MoveNativeEntryFocus(unsigned char* self) noexcept {
    const wchar_t* names[2]={st.room ? L"Button_Mission" : L"ButtonGotoSelectMission",
                             st.room ? L"Button_Exit" : L"ButtonGotoTitle"};
    for(const wchar_t* name:names) {
        Shared target=Find(self,name);
        const bool enabled=target.object && target.control && static_cast<const unsigned char*>(target.object)[kComponentEnabled];
        if(enabled)reinterpret_cast<FocusComponentFn>(image+kFocusComponent)(target.object,true);
        Release(target);
        if(enabled)return;
    }
}
void NativeEntryVisible(unsigned char* self,void* button,bool visible) noexcept {
    reinterpret_cast<EnableComponentFn>(image+kEnableComponent)(button,visible);
    if(!visible) {
        // Parent navigation precedes its children's pending->current update. Commit *our* button's disable now:
        // otherwise a hidden entry can still be selected for one frame. Showing uses the native transition path.
        static_cast<unsigned char*>(button)[kComponentEnabled]=0;
        if(reinterpret_cast<HasFocusFn>(image+kHasFocus)(button))MoveNativeEntryFocus(self);
    }
    Show(button,visible);
}
void EnsureNativeEntry(unsigned char* self) noexcept {
    if(st.nativeEntry.attempted || !nativeEntryOk)return;
    st.nativeEntry.attempted=true;
    // Old/foreign layouts can keep using the hotkey. Never create a button outside our installed layout contract.
    Shared root=Find(self,kRootName);
    const bool installed=root.object!=nullptr;
    Release(root);
    if(!installed)return;
    Shared parent=Find(self,st.room ? L"ButtonsGroup" : L"LeftButtonsBase2");
    if(!parent.object || !parent.control){Release(parent);return;}
    InterlockedIncrement(&parent.control->uses);
    Shared parentCopy=parent,button{};
    reinterpret_cast<CreateButtonFn>(image+kCreateButton)(self,&button,&parentCopy,kNativeEntryName); // consumes copy
    Release(parent);
    if(!button.object || !button.control){Release(button);Log("ROOMUI native entry absent: reinstall layouts; hotkey remains available");return;}
    // Disable before binding too: a failed weak/action allocation must never leave a hidden focusable Button behind.
    NativeEntryVisible(self,button.object,false);
    st.nativeEntry.ready=BindNativeEntryAction(self,button.object,L"Click",&NativeEntryClicked);
    if(st.nativeEntry.ready) {
        BindNativeEntryAction(self,button.object,L"focus",&NativeEntryFocused);
        BindNativeEntryAction(self,button.object,L"kill_focus",&NativeEntryUnfocused);
        st.nativeButton=button;
    } else Release(button);
    Log("ROOMUI native %s menu entry=%d (stock Button Click/focus, native weak-screen lifetime)",
        st.room ? "room" : "HQ",st.nativeEntry.ready);
}
void NativeEntryDisplay(unsigned char* self,bool shown) noexcept {
    if(!st.nativeEntry.ready)return;
    const Shared& button=st.nativeButton;
    if(button.object && button.control) {
        const wchar_t* label=Title(false);
        if(st.nativeLabel!=label) {
            Shared text=LockButtonLabel(button.object);
            if(text.object) {
                // Button owns ui::TextField, not HUiTextField: its native SetText accepts a nullable font override.
                reinterpret_cast<SetButtonTextFn>(image+kSetButtonText)(text.object,label,nullptr);
                if(Cfg().debug && !st.nativeLabel)Log("ROOMUI native %s button label initialized",st.room ? "room" : "HQ");
                st.nativeLabel=label;
            }
            Release(text);
        }
        NativeEntryVisible(self,button.object,shown && st.nativeLabel!=nullptr);
    }
}
// The stock class / weapon select entries (HQ ButtonGotoSelectArmy and split screen's 2P pair -> lyt_HUiHQSoldierSelect,
// the room's Button_Weapon -> Request_Equipment) go: 整备 is the one place weapons and the class are picked (6 classes;
// the stock screens know 4; split screen's second player is edited there too). Every frame: the screen's own update may
// enable them again. RoomLoadout turned off mid-screen does not bring them back (the stock state they had is not known):
// the next time the screen is built it has them.
void HideStockEntries(unsigned char* self) noexcept {
    if(!nativeEntryOk || !armoryui::Installed())return;   // no 整备 (its contracts refused): the stock entries are the way in
    if(!armoryui::Home() && !st.nativeEntry.ready)return;   // AutoSortiePrep=0 and no 整备 button bound: the same
    static constexpr const wchar_t* kRoom[]={L"Button_Weapon"};
    static constexpr const wchar_t* kHq[]={L"ButtonGotoSelectArmy",L"ButtonGotoSelectArmy2P_1",L"ButtonGotoSelectArmy2P_2"};
    const wchar_t* const* const names=st.room ? kRoom : kHq;
    const int n=static_cast<int>(st.room ? std::size(kRoom) : std::size(kHq));
    int hidden=0;
    for(int i=0;i<n;++i) {
        Shared button=Find(self,names[i]);
        __try {
            if(button.object && button.control){NativeEntryVisible(self,button.object,false);++hidden;}
        } __except(EXCEPTION_EXECUTE_HANDLER){}
        Release(button);
    }
    if(!st.stockHidden) {
        st.stockHidden=true;
        Log("ROOMUI %d of the %s's %d stock loadout buttons in its layout: hidden, 整备 picks the weapons and the class",
            hidden,st.room ? "room" : "HQ",n);
    }
}
// A TextField's text, font colour and shown flag (the canonical call: index by name, then the TextField at it, 0x886800).
// No text: the empty text (what SetText gives a null one: 0x86369F), as the layout file has it.
void SetText(unsigned char* self,int slot,const wchar_t* name,const wchar_t* text,std::uint32_t rgba=kWhite) noexcept {
    const bool shown=text && *text;
    if(!Changed(slot,Hash(text,rgba,shown)))return;
    const WideString n=Wide(name);
    Shared field{},node{};
    bool done=false;
    __try {
        const int index=reinterpret_cast<FindIndexFn>(image+kFindIndex)(self,&n);
        if(index>=0) {
            reinterpret_cast<AtFn>(image+kTextAt)(self,&field,index);
            reinterpret_cast<AtFn>(image+kComponentAt)(self,&node,index);
        }
        // SetText does nothing while the field has no font yet (+0x228 null: its first instruction): not written then.
        done=field.object && *reinterpret_cast<void* const*>(static_cast<unsigned char*>(field.object)+kTextFont);
        if(done) {
            reinterpret_cast<SetTextFn>(image+kSetText)(field.object,shown ? text : L"");
            float colour[4];
            RgbaFloat(rgba,colour);
            std::memcpy(static_cast<unsigned char*>(field.object)+kFontColour,colour,sizeof(colour));
        }
        if(node.object)Show(node.object,shown);
    } __except(EXCEPTION_EXECUTE_HANDLER){ done=false; }
    Release(field);
    Release(node);
    if(!done)st.written.key[slot]=~0ull;   // tried again next frame
}
// --- 整备 opened (armory.h) over st.menu loaded from the ini now (Opened) ---
void OpenArmory(unsigned char* self,armoryui::Where where,int tab=-1,bool waitInput=false,bool overMap=false) noexcept {
    Opened();
    // the lobby has no 3D model view of its own
    armoryui::Open(self,where,&st.menu,&IniRead,nullptr,previewOk && where!=armoryui::Where::lobby,tab,waitInput,overMap);
}
armoryui::Where Here() noexcept { return st.room ? armoryui::Where::room : armoryui::Where::hq; }

// --- 出击准备 opened by itself, once per HQ / room screen object (room_ui_logic.h AutoOpenDue) ---
// The screen object it was tried on (opened or not), cleared by that object's destructor (HqGoneHook / RoomGoneHook): a
// new screen at its address is a new screen (every return from a mission builds a new HQ: docs/re/worldmap-hq-open-re.md §1;
// every room created / joined a new HUiRoom).
std::atomic<unsigned char*> autoTried{nullptr};
Shared* __fastcall ApplyInfoTarget(ApplyInfo* info) noexcept { return info->target; }
void* const kApplyInfoVtable[]={reinterpret_cast<void*>(&ApplyInfoTarget)};
// `button` pressed by the stock ButtonApply (kAutoMissionSigs); nullptr when done, else why not.
const char* Press(unsigned char* self,Shared& button) noexcept {
    __try {
        if(!button.object || !button.control)return "not in the layout";
        void* const cast=reinterpret_cast<DynamicCastFn>(image+kDynamicCast)(button.object,0,image+kComponentType,image+kButtonType,0);
        if(!cast)return "not a HUiButton";
        if(!reinterpret_cast<HasActionFn>(image+kHasAction)(cast,L"Click"))return "it has no Click action";
        ApplyInfo info{kApplyInfoVtable,&button};
        reinterpret_cast<ButtonApplyFn>(image+kButtonApply)(self,&info);
    } __except(EXCEPTION_EXECUTE_HANDLER){ return "the press faulted"; }
    return nullptr;
}
bool PressNamedButton(unsigned char* self,const wchar_t* name) noexcept {
    if(!pressOk || !name || !*name)return false;
    Shared button=Find(self,name);
    bool enabled=false;
    __try { enabled=button.object && button.control && static_cast<const unsigned char*>(button.object)[kComponentEnabled]; }
    __except(EXCEPTION_EXECUTE_HANDLER){ enabled=false; }
    const char* why=enabled ? Press(self,button) : "the button is missing or disabled";
    Release(button);
    if(why)Log("ROOMUI %ls not pressed (%s)",name,why);
    else Log("ROOMUI %ls pressed (the stock ButtonApply way)",name);
    return !why;
}
// 整备 asked for the world map (armory.h TakeMapRequest): the screen's own mission select button pressed the stock way,
// after the screen's own update (as when the player confirms it). In the room that is Button_MissionSelect alone (the
// host's); Button_Mission there is 准备, not a way to the map.
bool OpenMissionSelect(unsigned char* self) noexcept {
    return PressNamedButton(self,st.room ? L"Button_MissionSelect" : L"ButtonGotoSelectMission");
}
void AutoGone(unsigned char* self) noexcept {
    unsigned char* tried=self;
    autoTried.compare_exchange_strong(tried,nullptr);
}
// Whether 整备 is the picture of the screens (armory.h SetHome): the switches, and everything it needs checked out.
bool HomeOn() noexcept { return Cfg().enabled && Cfg().roomLoadout && Cfg().autoSortiePrep && armoryui::Installed() && pressOk; }
// In the followed screen's frame: 整备 kept open on it. From its first frame, before it has its input (drawn, waiting);
// after that only when the screen has its input and nothing of ours is on the way (the mission select asked, a pack
// switch, for which the HQ needs its input).
void KeepArmory(unsigned char* self,bool hasInput) noexcept {
    if(!armoryui::Home() || armoryui::Busy() || !HomeOpenDue(hasInput,autoTried.load()==self,PackSwitchAsked()))return;
    const bool first=autoTried.load()!=self;
    autoTried.store(self);
    OpenArmory(self,Here(),first ? -1 : armoryui::LastTab(),!hasInput);
}

// --- One frame of either screen ---
// Off (Enabled / RoomLoadout turned 0 since the load): the screen's own update with its own ctx, nothing read; the menu
// dropped, the preview put back, and what the menu drew on this screen taken back (write-on-change: once).
std::uint64_t Off(Screen& screen,unsigned char* self,void* ctx) noexcept {
    if(armoryui::IsOpen())Log("ROOMUI 整备 closed: RoomLoadout / Enabled turned off");
    armoryui::Forget();st.armoryTake=false;
    armoryui::SetHome(false);
    st.held=rm::Keys{};st.gate=Gate{};
    NativeEntryInput(st.nativeEntry,false);NativeEntryDisplay(self,false);
    HidePreview();
    roompreview::TickPreview(false);
    return screen.next(self,ctx);
}
std::uint64_t Frame(Screen& screen,unsigned char* self,void* ctx) noexcept {
    uiThread.store(GetCurrentThreadId());
    UseTextLanguage();   // every frame of the room / HQ screens (the menus draw from here; no mission tick runs in them)
    if(resetAsked.exchange(false)) {
        Log("ROOMUI a mission started since the last screen frame: the room is left, the menu dropped");
        ForgetMenu();
        st.held=rm::Keys{};
    }
    if(!Follow(self,screen.room))return screen.next(self,ctx);   // a replaced object finishing: nothing of the menu
    PvpRoomTick();       // capability advertisement only; native team changes stay on the game-thread PvpFrame
    RoomPvpTick();       // this member's faction pick, the host's settings and start lock (room_pvp.cpp)
    Outfit41RoomTick();   // the EDF4.1 outfit told to the room whatever the menu's switches (outfit41.cpp)
    KeyConfigTick();      // the keys seeded into / read from the game's key store (keyconfig.cpp)
    HostSettingsRoomTick();   // this machine's word to the room, the host's settings and the room's builds (host_settings.h)
    Edf5OnlineRoomTick(); // this machine's word that it creates every player of an EDF5/4.1 mission (edf5online_room.cpp)
    const bool on=Cfg().enabled && Cfg().roomLoadout;
    const SwitchPlan sw=PlanSwitches(st.switches,on,Cfg().roomPreSync,screen.room);
    if(sw.leave) {   // a switch turned off: withdrawn, and the next mission does not take the host's list either
        roomsync::LeaveRoomSync();
        roomsync::ForgetRoomList();
        Log("ROOMSYNC stopped (Enabled / RoomLoadout / RoomPreSync off): this machine's keys withdrawn, the host's list dropped");
    }
    if(sw.pass)return Off(screen,self,ctx);
    bool hasInput=false;
    __try { hasInput=reinterpret_cast<GetInputFn>(image+kGetInput)(self,ctx)!=nullptr; } __except(EXCEPTION_EXECUTE_HANDLER){ hasInput=false; }
    EnsureNativeEntry(self);
    const rm::Keys down=KeysDown(ReadRaw(),static_cast<std::uint16_t>(Cfg().roomLoadoutButton));
    const rm::Keys press=rm::Presses(st.held,down);
    armoryui::SetHome(HomeOn());
    if(screen.room)roomsync::SetRoomArmed(roomnative::NativeReady(self));   // 准备 is the room's own handshake, told to the host's gate
    // The toggle only opens 整备 (its own keys close it, armory_logic.h).
    if(hasInput && press.toggle && !armoryui::Home() && !armoryui::IsOpen() && !st.armoryTake)OpenArmory(self,Here());
    // The world map asked 出击准备 back (its select closing the stock way over this screen): opened at once,
    // drawn over the select while it slides away and waiting for this screen's input (armory_logic.h Arrival), so no
    // frame of the select's windows moving or of this screen's own menu shows between the map and 整备.
    if(!armoryui::IsOpen() && !st.armoryTake) {
        const int tab=armoryui::TakeOpenAsk();
        if(tab>=0) {
            OpenArmory(self,Here(),tab,!hasInput,true);
            Log("ROOMUI 整备 opened at tab %d from the world map%s",tab,hasInput ? "" : " (waiting for the screen's input)");
        }
    }
    KeepArmory(self,hasInput);
    st.armoryTake=armoryui::Frame(self,hasInput,down.toggle);
    // Open the next screen only after the closing input is released; otherwise the same Esc also closes the map.
    const bool mapAsked=hasInput && !st.armoryTake && armoryui::TakeMapRequest();
    // The screen reads no input while 整备 is up, nor ever while 整备 is its picture (its buttons are not seen), nor in
    // the frame its mission select is pressed for it: the key would press the focused button as well, a second select
    // (2026-12-21 18:39:33). A pack switch reads the HQ's input itself (pack_switch.cpp).
    const bool take=TakeInput(st.gate,false,AnyDown(down)) || st.armoryTake || mapAsked ||
                    (armoryui::Home() && !(PackSwitchAsked() && !armoryui::IsOpen()));
    const bool entryShown=!armoryui::Home() && !armoryui::IsOpen() && !st.armoryTake;
    NativeEntryInput(st.nativeEntry,entryShown && hasInput && !st.gate.latched && Foreground());
    NativeEntryDisplay(self,entryShown);
    HideStockEntries(self);
    std::uint64_t result;
    if(take && ctx) {
        alignas(16) unsigned char copy[kCtxSize];
        std::memcpy(copy,ctx,kCtxSize);
        std::memset(copy+kCtxInput,0,sizeof(void*));
        result=screen.next(self,copy);
    } else result=screen.next(self,ctx);
    if(mapAsked)armoryui::MapPressed(OpenMissionSelect(self));
    if(const wchar_t* name=hasInput && (armoryui::IsOpen() || !st.armoryTake) ? armoryui::TakeButtonRequest() : nullptr)
        if(!PressNamedButton(self,name))armoryui::ButtonRefused(name);
    if(TakeNativeEntry(st.nativeEntry,self==st.self && !followedGone.load() && !armoryui::IsOpen())) {
        OpenArmory(self,Here());
        st.gate.latched=true;
        NativeEntryInput(st.nativeEntry,false);
        NativeEntryDisplay(self,false);
    }
    if(st.nativeFocused && hasInput) {
        wchar_t key[128],line[kLineMost];
        ToggleName(key,128);
        if(key[0])EntryLine(key,line,kLineMost);
        else wcscpy_s(line,Title(false)); // the native menu remains available when both shortcut bindings are disabled
        SetText(self,kSlotNativeDesc,L"MenuDescText",line);
    }
    roomshare::RoomShareTick(entryShown && hasInput && !st.gate.latched && Foreground(),screen.room);   // Ctrl+Shift+C / V (room_share.h)
    if(sw.tick)roomsync::TickRoomSync();
    // The 3D preview shows only in 整备's viewport (the 支援编成 / 载具 pages). Closed, nothing of ours is drawn on the
    // screen: the entry is the native button (its description, MenuDescText, names the shortcut on focus), never a line
    // of our own in HUiMainFrame's guide band (2026-10-25: it covered EDF6Coop's label there).
    DrivePreview();
    return result;
}

// --- The equipment handlers of the room and of the lobby, to 整备 ---
// HUiRoom / HUiLobby register Request_Equipment / Request_Equip by a lea of the member function (0x8F2F9B, 0x8E3C9A):
// pointed at these instead (RedirectEquip). They run inside the button's own action list: only asked here, opened by the
// screen's next frame.
using EquipFn=void(__fastcall*)(unsigned char*,void*);
constexpr unsigned kRoomEquip=0x8FC020,kRoomEquipLea=0x8F2F9B,kLobbyEquip=0x8EC020,kLobbyEquipLea=0x8E3C9A;
bool EquipOurs() noexcept { return Cfg().enabled && Cfg().roomLoadout && armoryui::Installed(); }
void __fastcall RoomEquip(unsigned char* self,void* info) noexcept {
    if(!EquipOurs()){reinterpret_cast<EquipFn>(image+kRoomEquip)(self,info);return;}
    armoryui::AskOpen(armory::tabs::kPlayer);
}
std::atomic<unsigned char*> lobbyAsked{nullptr};
void __fastcall LobbyEquip(unsigned char* self,void* info) noexcept {
    if(!EquipOurs()){reinterpret_cast<EquipFn>(image+kLobbyEquip)(self,info);return;}
    lobbyAsked.store(self);
}
// The lobby (no room joined yet): its own menu stays, 整备 opens over it for its 装备 button and closes back to it.
std::uint64_t LobbyFrame(Screen& screen,unsigned char* self,void* ctx) noexcept {
    static unsigned char* on=nullptr;   // the lobby 整备 was opened on
    const bool asked=lobbyAsked.load()==self;
    if(!asked && on!=self)return screen.next(self,ctx);
    uiThread.store(GetCurrentThreadId());
    bool hasInput=false;
    __try { hasInput=reinterpret_cast<GetInputFn>(image+kGetInput)(self,ctx)!=nullptr; } __except(EXCEPTION_EXECUTE_HANDLER){ hasInput=false; }
    if(asked) {
        lobbyAsked.store(nullptr);
        if(hasInput && EquipOurs() && !armoryui::Busy()){UseTextLanguage();OpenArmory(self,armoryui::Where::lobby);on=self;}
    }
    const bool take=on==self && armoryui::Frame(self,hasInput,false);
    if(!take)on=nullptr;
    if(!take || !ctx)return screen.next(self,ctx);
    alignas(16) unsigned char copy[kCtxSize];
    std::memcpy(copy,ctx,kCtxSize);
    std::memset(copy+kCtxInput,0,sizeof(void*));
    return screen.next(self,copy);
}
std::uint64_t __fastcall LobbyHook(unsigned char* self,void* ctx) { return LobbyFrame(screens[2],self,ctx); }
void* __fastcall LobbyGoneHook(unsigned char* self,unsigned flags) {
    armoryui::ScreenGone(self);
    unsigned char* asked=self;
    lobbyAsked.compare_exchange_strong(asked,nullptr);
    return screens[2].gone(self,flags);
}
// `lea rax,[handler]` at `at` -> [hook], through a jump near it (the operand is 32 bits).
bool RedirectEquip(unsigned at,unsigned handler,EquipFn hook,const char* what) noexcept {
    unsigned char was[7]={0x48,0x8D,0x05},now[7]={0x48,0x8D,0x05};
    const auto rel=static_cast<std::int32_t>(handler-(at+7));
    std::memcpy(was+3,&rel,4);
    void* const thunk=Matches(at,was,sizeof(was)) ? AllocateNearThunk(image+at,reinterpret_cast<void*>(hook)) : nullptr;
    if(thunk) {
        const auto to=static_cast<std::int32_t>(static_cast<unsigned char*>(thunk)-(image+at+7));
        std::memcpy(now+3,&to,4);
        if(edf::PatchCode(image+at,was,now,sizeof(now)))return true;
    }
    Log("HOOK roomui REFUSED: the %s's equipment handler registration at EDF+0x%X is not as expected",what,at);
    return false;
}
std::uint64_t __fastcall RoomHook(unsigned char* self,void* ctx) { return Frame(screens[0],self,ctx); }
std::uint64_t __fastcall HqHook(unsigned char* self,void* ctx) { return Frame(screens[1],self,ctx); }
void* __fastcall RoomGoneHook(unsigned char* self,unsigned flags) { armoryui::ScreenGone(self); NoteGone(self); AutoGone(self); return screens[0].gone(self,flags); }
void* __fastcall HqGoneHook(unsigned char* self,unsigned flags) { armoryui::ScreenGone(self); NoteGone(self); AutoGone(self); return screens[1].gone(self,flags); }

bool AllMatch(const Sig* sigs,std::size_t n,const char* what,const char* then) noexcept {
    for(std::size_t i=0;i<n;++i)
        if(!Matches(sigs[i].rva,sigs[i].bytes,sigs[i].size)) {
            Log("HOOK roomui REFUSED: %s: the code at EDF+0x%X is not as expected (%s)",what,sigs[i].rva,then);
            return false;
        }
    return true;
}
// An older EDF6Coop refuses a room slot another plugin already hooked. Member-attribute ABI v1 arrived together
// with Coop's chaining support (#33): a disk image exposing it can load after us. Probe its exports without executing
// or registering it; the real mod loader must still run its initialization. Unknown/old builds retain the guard.
bool CoopStillToLoad() noexcept {
    wchar_t path[MAX_PATH];
    const wchar_t* ini=ConfigPath();
    if(!ini || wcscpy_s(path,ini))return false;
    wchar_t* slash=wcsrchr(path,L'\\');
    if(!slash || wcscpy_s(slash+1,static_cast<std::size_t>(std::end(path)-(slash+1)),L"EDF6Coop.dll"))return false;
    return GetFileAttributesW(path)!=INVALID_FILE_ATTRIBUTES && !GetModuleHandleW(L"EDF6Coop.dll") &&
           !HasDllExport(path,"EDF6CoopGetMemberAttributeApi");
}
// The screen's destructor chained first (whatever its slot holds now): without it a new screen at a dead one's address
// would inherit its menu, so a screen whose destructor cannot be chained gets no menu.
bool ChainGone(Screen& s,void* hook) noexcept {
    void** const slot=reinterpret_cast<void**>(image+s.goneSlot);
    void* const current=Readable(slot,8) ? *slot : nullptr;
    if(!current){Log("HOOK roomui REFUSED: the %s screen's destructor slot is not readable / empty",s.name);return false;}
    if(current!=image+s.goneStock)Log("HOOK roomui: the %s screen's destructor chains onto %p (another plugin)",s.name,current);
    s.gone=reinterpret_cast<GoneFn>(current);
    if(PatchVtableSlot(slot,current,hook))return true;
    Log("HOOK roomui REFUSED: the %s screen's destructor slot could not be patched",s.name);
    return false;
}
bool Chain(Screen& s,void* hook,void* goneHook) noexcept {
    void** const slot=reinterpret_cast<void**>(image+s.slot);
    if(!Readable(slot,8)){Log("HOOK roomui REFUSED: the %s screen's OnUpdate slot is not readable",s.name);return false;}
    void* const current=*slot;
    if(!current){Log("HOOK roomui REFUSED: the %s screen's OnUpdate slot is empty",s.name);return false;}
    if(s.room && current==image+s.stock && CoopStillToLoad()) {
        Log("HOOK roomui REFUSED: the room: an older EDF6Coop.dll is beside us but not loaded yet (it would refuse a chained room slot); "
            "the room menu is off this run, the HQ's is not");
        return false;
    }
    if(current!=image+s.stock)Log("HOOK roomui: the %s screen's OnUpdate chains onto %p (another plugin: EDF6Coop)",s.name,current);
    if(!ChainGone(s,goneHook))return false;
    s.next=reinterpret_cast<UpdateFn>(current);
    s.ok=PatchVtableSlot(slot,current,hook);
    return s.ok;
}
}  // namespace

bool RoomSlotCoopStillToLoad() noexcept { return CoopStillToLoad(); }

bool InstallRoomUi() noexcept {
    constexpr const char* kUntouched="both screens stay as they are";
    // RoomLoadout=0 at load: nothing is installed, nothing checked (config.h: both screens untouched; the room pre-sync never
    // runs). Turning it on takes a restart. Enabled (the plugin's live switch) and RoomLoadout turned 0 later: the frames
    // pass straight through (Off).
    if(!Cfg().roomLoadout) {
        Log("HOOK roomui off (RoomLoadout=0 at load): nothing installed, both screens untouched, no room pre-sync");
        return false;
    }
    if(!AllMatch(kDrawSigs,std::size(kDrawSigs),"the layout calls",kUntouched) ||
       !AllMatch(kScreenSigs,std::size(kScreenSigs),"the screens' updates",kUntouched))
        return false;
    pressOk=AllMatch(kAutoMissionSigs,std::size(kAutoMissionSigs),"the screens' mission select button press",
                     "整备 cannot press the screens' buttons: it opens over the stock menu, not instead of it");
    nativeEntryOk=AllMatch(kNativeMenuSigs,std::size(kNativeMenuSigs),"the native menu button contracts","hotkey menu still available");
    if(nativeEntryOk) {
        const auto* const table=reinterpret_cast<const void* const*>(image+kHqActionTable);
        nativeEntryOk=table[0]==image+kHqActionDestroy && table[1]==image+kHqActionInvoke;
    }
    padOk=AllMatch(kPadSigs,std::size(kPadSigs),"the pad table","the menu: keyboard only");
    previewOk=roompreview::InstallPreviewHooks();
    Log("HOOK roomui preview=%d (0: 整备's viewport stays an opaque box)",previewOk);
    Log("HOOK roomui native dialogs=%d (the room share's)",nativedialog::InstallNativeDialog());
    roomshare::InstallRoomShare();
    roomnative::InstallRoomNative();
    if(!armoryui::Install())Log("HOOK roomui 整备 not installed (its draw contract did not check out): the loadout screen is not opened");
    const bool room=Chain(screens[0],reinterpret_cast<void*>(&RoomHook),reinterpret_cast<void*>(&RoomGoneHook));
    const bool hq=Chain(screens[1],reinterpret_cast<void*>(&HqHook),reinterpret_cast<void*>(&HqGoneHook));
    if(armoryui::Installed()) {
        const bool lobby=Chain(screens[2],reinterpret_cast<void*>(&LobbyHook),reinterpret_cast<void*>(&LobbyGoneHook)) &&
                         RedirectEquip(kLobbyEquipLea,kLobbyEquip,&LobbyEquip,"lobby");
        const bool equip=room && RedirectEquip(kRoomEquipLea,kRoomEquip,&RoomEquip,"room");
        Log("HOOK roomui the stock equipment page's handlers to 整备: lobby=%d room=%d",lobby,equip);
    }
    Log("HOOK roomui room=%d hq=%d (the support loadout menu in the online room and the offline HQ)",room,hq);
    return room || hq;
}

void ResetRoomUi() noexcept {
    // MissionStart's / MissionSync's thread is not known to be the UI thread: the state is the UI thread's, and
    // room_sync.h / room_preview.h are called from it only. Asked here, done by the next screen frame (Frame). The
    // menu's dialog does not wait for that frame (the room may not update again before the load: the host started the
    // mission while this machine's menu was open): its own frame closes it (room_dialog.h RequestCloseDialogs).
    resetAsked.store(true);
    nativedialog::RequestCloseDialogs();
}
}  // namespace crew
