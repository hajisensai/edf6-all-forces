// The world map mission select: worldmap.h. EDF.dll TimeDateStamp 0x678CCB46, RVAs; the RE is
// docs/re/worldmap-select-re.md (draw slot, layout, cursor, input, viewport) and docs/plans/plan-2026-11-10-worldmap.md §2.
//
// ui::HUiHQMissionSelect's vtable 0x18052E8, three slots chained (read and chained, never assumed stock):
//  - slot 1, OnUpdate 0x8A4F60 (UI thread): the list's elements hidden (shown flag +0x1F8), the new screen's input
//    read (Map.dc.html; docs/plans/plan-2026-11-28-armory-redesign.md §2): the left list by chapter (mission_list_logic.h;
//    up / down walk it, PgUp / PgDn change chapter, the filter chips, typing searches), the difficulty in place
//    (left / right, X, a click: 0xDC0A0 as the stock dialog's result sets it; the dialog still opens at 出击, on it),
//    the presets, 出击, the map (a left drag pans, the wheel zooms, the right stick pans, LT / RT zoom, R3 / R go to
//    the current mission; a marker clicked: a gathered one zooms in until it splits, a mission's chooses it), the
//    任务包 chip / Tab / BACK (the mission packs: pack_switch.cpp AskMissionPack, the select closed with its stock 返回
//    and the HQ under it switching), B / Esc back to the stock parent (HQ / room); only while the
//    select owns the input: ctx+8, its ui::Input*, not null. Choosing goes through the
//    native focus 0x953350, confirming through the stock (A / Enter) or 0x8A85C0 (a click). The stock OnUpdate gets
//    a copy of the input without up / down / left / right (and without its confirm on a frame that chose); on a
//    frame the mouse or the pad's map keys used, a ctx with +8 null (§5.2: no scroll, no button; its cursor refresh
//    still runs). A room guest (+0x7B4 bit 0 clear) sees the host's choice: the list follows the stock cursor.
//  - slot 2, Draw 0x7FA970 (the render command queue's thread): the map drawn into the select's viewport (ctx+0x398)
//    on its D3D11 context (ctx+8) through ui_gpu.h (the shared private pipeline; the tiles' cache is this file's
//    TileCache), then the stock draw, then the whole new screen over all of it: the map with its routes and markers
//    (gathered by zoom: worldmap_logic.h Gather), the top bar with its 任务包 menu, the list, the right column, the key
//    bar (none of the stock windows kept); every later screen
//    (a dialog, the main frame) over all.
//  - slot 5, the scalar deleting destructor 0x8A3650: the object's end. Every texture and the device state go with it
//    (the next select makes them again); the tiles file stays open (worldmap_tiles.h: its table read once).
// The tiles file (Mods/Plugins/EDF6VehicleCrew.worldmap.bin) is opened at the first select; when it cannot be (not
// installed, another layout) the log says why once and every select stays stock. The same when the draw cannot run
// on this device (the list is hidden only once the map has been drawn).
#include "worldmap.h"
#include "ui_text.h"
#include "ime_window.h"
#include "ui_chrome.h"
#include "armory.h"
#include "armory_draw.h"
#include "worldmap_strategy_logic.h"
#include "mission_packs.h"
#include "armory_presets.h"
#include "armory_tabs.h"
#include "weapon_equip.h"
#include "campaign.h"
#include "mission_list_logic.h"
#include "focus_nav.h"
#include "range_place.h"
#include "menu_pad.h"
#include "edf41net.h"
#include "worldmap_tiles.h"
#include "edf/input_source.h"
#include "edf_layout.h"
#include "config.h"
#include "plugin_log.h"
#include "infantryscope.h"
#include "loadout_store.h"
#include "room_sync.h"
#include "memory.h"
#include "map.h"

#include <Xinput.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <new>
#include <vector>
#include "i18n.h"

namespace crew {
namespace {
using namespace worldmap;
namespace gpu=uigpu;
namespace ml=worldmap::list;

// --- The game's side (EDF.dll 0x678CCB46) ---
constexpr unsigned kUpdateSlot=0x18052F0,kUpdate=0x8A4F60;   // vtable 0x18052E8 slot 1: OnUpdate(this, UpdateContext*)
constexpr unsigned kDrawSlot=0x18052F8,kDraw=0x7FA970;       // slot 2: HUiBase::Draw(this, xgl::gs::Context*)
constexpr unsigned kGoneSlot=0x1805310,kGone=0x8A3650;       // slot 5: (this, flags): ~HUiHQMissionSelect, delete 0x920
constexpr unsigned kFind=0x839FD0;          // HUiLayout: (this, shared_ptr<ui::Component>* out, const std::wstring* name)
constexpr unsigned kRowCount=0xE0650;       // int (cfg): the mode's list rows
constexpr unsigned kChildIndex=0x52DE0;     // u32 (const Handle*, i): the node's i-th child's index
constexpr unsigned kNodeType=0x52E50;       // (const Handle*): 1 a string, 3 an array
constexpr unsigned kNodeCount=0x53060;      // int (const Handle*): an array's children
constexpr unsigned kNodeText=0x551E0;       // const wchar_t* (const Handle*): a string node's text
constexpr std::size_t kGameStatus=0x20B2890,kModeCfg=0x130,kListDoc=0xF0;   // [GS]+0x130: the list's mode config, +0xF0 its table
constexpr std::size_t kCursor=0x778,kEntries=0x798,kEntriesEnd=0x7A0,kEntrySize=0x14;   // the select's cursor, display list
constexpr std::size_t kShown=0x1F8;         // a Component's shown flag
constexpr std::size_t kCtxSize=0x18,kCtxInput=0x8,kCtxDt=0x10;   // UpdateContext {.., ui::Input*, float dt}
constexpr std::size_t kDrawDevice=0x8,kDrawViewport=0x398;       // xgl::gs::Context: ID3D11DeviceContext*, {x, y, w, h}
constexpr unsigned kFocus=0x953350;     // (HuiButtonListUtil* select+0x770, int i): the native focus to display entry i
constexpr unsigned kConfirm=0x8A85C0;   // cbRequestMission(select, const Result*): confirms entry +0x778 (rdx not read)
constexpr unsigned kVerticalMouseCall=0x83FAE3,kVerticalMouse=0x7F0480;
constexpr unsigned kTextOf=0x7A3500;    // const wchar_t* (text table, const wchar_t* key)
constexpr unsigned kNumber=0x52F50;     // double (const Handle*): a number node's value
constexpr unsigned kNotOpenKey=0x1810C80;   // L"MissionSelect_NotOpenMissionTitle" (the locked row's title, 0x9591B6)
constexpr std::size_t kTextTable=0x20B29A8,kTitles=0x248,kCurrent=0x48;   // [EDF+..]: texts; [GS]+0x248 the TXT list; GS+0x48
constexpr std::size_t kButtons=0x770,kSelectMode=0x7B4;   // the select's HuiButtonListUtil; +0x7B4 bit 0: confirmable
constexpr std::size_t kRepeat=0x4528;
constexpr unsigned kTransform=0x7F9E90;   // float* (HUiBase*, float out[16]): the screen's transform (HUiBase::Draw 0x7FAA0A)   // ui::Input: every pad's repeat mask (1 up, 2 down, 4 left, 8 right)
constexpr unsigned kLeftBit=4,kRightBit=8;
// ui::Input (docs/re/worldmap-select-re.md §8.2): the pads' slots +0x4518 (two ints), each pad's record pad * 0xDD0 with
// its pressed mask at +0xDBC, the merged masks +0x4520..+0x452C (held, pressed, repeat, released); 0x80 = 返回.
constexpr std::size_t kInputPads=0x4518,kPadRecord=0xDD0,kPadPressed=0xDBC,kInputPressed=0x4524;
using crew::worldmapui::kInputCopy;
constexpr unsigned char kBackBit=0x80;
constexpr std::size_t kInputHeld=0x4520,kPadHeld=0xDB8,kPadRepeat=0xDC0;   // the merged held mask; a pad's held / repeat
constexpr unsigned kNavBits=0x0F,kConfirmBit=0x40;   // up, down, left, right; 決定
// GameStatus: the difficulty +0x4C, +0x300 set: all five offered (the dialog's constructor 0x88623E); its setter
// 0xDC0A0 (GS, d, true: the save's copy +0x57A8 too), as the dialog's result handler calls it.
constexpr std::size_t kDifficulty=0x4C,kAllDifficulties=0x300;
constexpr unsigned kSetDifficulty=0xDC0A0;
constexpr unsigned kInvokeSlot=0x18053A0,kInvoke=0x8A4060;   // Agent_Object<HUiHQMissionSelect> vtable 0x1805398 slot 1
constexpr std::size_t kFunctorScreen=0x8,kFunctorPmf=0x18;

struct Sig { unsigned rva; const unsigned char* bytes; std::size_t size; };
const unsigned char kUpdateSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x18,0x48,0x89,0x70,0x20,0x55,0x57,0x41,0x55,0x41};
const unsigned char kDrawSig[]={0x48,0x89,0x5C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x55,0x57,0x41,0x56,0x48,0x8D};
// mov [rsp+8],rbx; push rdi; sub rsp,20h; mov ebx,edx; mov rdi,rcx; call ~HUiHQMissionSelect 0x8A31B0; test bl,1; je;
// mov edx,920h
const unsigned char kGoneSig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x8B,0xDA,0x48,0x8B,0xF9,0xE8,0x4C,0xFB,
    0xFF,0xFF,0xF6,0xC3,0x01,0x74,0x0D,0xBA,0x20,0x09,0x00,0x00};
const unsigned char kFindSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x40,0x48};
const unsigned char kShowSig[]={0xC6,0x87,0xF8,0x01,0x00,0x00,0x01};                     // 0x7E999C: mov byte [rdi+1F8h],1
const unsigned char kRowCountSig[]={0x48,0x8B,0x91,0xF0,0x00,0x00,0x00,0x48,0x85,0xD2,0x75,0x03,0x33,0xC0,0xC3,0x44};
const unsigned char kChildIndexSig[]={0x4C,0x8B,0x09,0x44,0x8B,0x51,0x08,0x44,0x8B,0xC2,0x4E,0x8D,0x04,0x85,0x00,0x00};
const unsigned char kNodeTypeSig[]={0x48,0x8B,0x11,0x48,0x85,0xD2,0x75,0x04,0x8D,0x42,0x05,0xC3,0x44,0x8B,0x49,0x08};
const unsigned char kNodeCountSig[]={0x48,0x8B,0x11,0x44,0x8B,0x49,0x08,0x4C,0x39,0x4A,0x18,0x76,0x26,0x48,0x8B,0x42};
const unsigned char kNodeTextSig[]={0x48,0x83,0xEC,0x28,0x4C,0x8B,0xD1,0xE8,0xC4,0xDC,0xFF,0xFF,0x84,0xC0,0x74,0x1A};
const unsigned char kKeyReadSig[]={0x48,0x8D,0x99,0xF0,0x00,0x00,0x00};   // 0xE0DAE (the row key reader): lea rbx,[rcx+0F0h]
// 0x8A2BC1 (the select's constructor): mov rcx,[GS]; add rcx,130h; call 0xE0650 (the rows of the list it shows)
const unsigned char kCfgSig[]={0x48,0x8B,0x0D,0xC8,0xFC,0x80,0x01,0x48,0x81,0xC1,0x30,0x01,0x00,0x00,0xE8};
// 0x8A85E8 (cbRequestMission): movsxd rcx,[rcx+778h]; cmp byte [rdi+7B0h],0; jne; lea rdx,[rcx+rcx*4];
// mov rax,[rdi+798h] (the cursor, the display list of 0x14-byte entries)
const unsigned char kCursorSig[]={0x48,0x63,0x89,0x78,0x07,0x00,0x00,0x80,0xBF,0xB0,0x07,0x00,0x00,0x00,0x75,0x1E,0x48,0x8D,
    0x14,0x89,0x48,0x8B,0x87,0x98,0x07,0x00,0x00};
const unsigned char kInputSig[]={0x4D,0x8B,0x75,0x08};          // 0x8A5029: mov r14,[r13+8] (the ctx's ui::Input*)
const unsigned char kDtSig[]={0xF3,0x41,0x0F,0x10,0x5D,0x10};   // 0x8A5303: movss xmm3,[r13+10h] (the ctx's dt)
const unsigned char kExecSig[]={0x48,0xFF,0x60,0x10};           // 0x11A43EA: jmp [rax+10h] (the UI draw command: slot 2)
const unsigned char kViewportSig[]={0x0F,0x11,0x81,0x98,0x03,0x00,0x00};   // 0x113E90B: movups [rcx+398h],xmm0
const unsigned char kDeviceSig[]={0x48,0x8B,0x49,0x08};         // 0x113E928: mov rcx,[rcx+8] (then RSSetViewports)
// 0x953350: test edx,edx; js; mov [rsp+8],rbx; mov [rsp+10h],rsi (the focus request, docs/re/worldmap-select-re.md §3.1)
const unsigned char kFocusSig[]={0x85,0xD2,0x0F,0x88,0x22,0x01,0x00,0x00,0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74};
const unsigned char kConfirmSig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x7C,0x24,0x18,0x55,0x48,0x8D,0x6C,0x24,0xA9};
const unsigned char kTextOfSig[]={0x48,0x89,0x5C,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x48};
const unsigned char kNumberSig[]={0x48,0x83,0xEC,0x28,0x4C,0x8B,0xD1,0xE8,0x54,0xFF,0xFF,0xFF,0x84,0xC0,0x74,0x11};
// 0x9591AF (a locked row's title): mov rcx,[EDF+20B29A8h]; lea rdx,[kNotOpenKey]; call 0x7A3500
const unsigned char kNotOpenSig[]={0x48,0x8B,0x0D,0xF2,0x97,0x75,0x01,0x48,0x8D,0x15,0xC3,0x7A,0xEB,0x00,0xE8,0x3E,0xA3,0xE4,0xFF};
// 0x958A66 (a row's title): mov rax,[GS]; mov rbx,rcx; mov r10,[rax+248h]
const unsigned char kTitleSig[]={0x48,0x8B,0x05,0x23,0x9E,0x75,0x01,0x48,0x8B,0xD9,0x4C,0x8B,0x90,0x48,0x02,0x00,0x00};
// 0x8A26AA (the select's constructor): test byte [rsi+7B4h],1 (0: the room guest's view, no button confirmable)
const unsigned char kModeSig[]={0xF6,0x86,0xB4,0x07,0x00,0x00,0x01};
// 0x8A5371 (the stock OnUpdate): lea r8,[r14+4528h] (the input's merged repeat mask)
const unsigned char kRepeatSig[]={0x4D,0x8D,0x86,0x28,0x45,0x00,0x00};
// 0xDC0B0: mov [rcx+48h],edx; test r8b,r8b; je; mov [rcx+57A4h],edx; ret (the current mission row, as the cursor sets it)
// 0x7F9E90: mov rax,rsp; mov [rax+8],rbx; mov [rax+10h],rsi; mov [rax+18h],rdi; push rbp
const unsigned char kTransformSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x08,0x48,0x89,0x70,0x10,0x48,0x89,0x78,0x18,0x55};
const unsigned char kCurrentSig[]={0x89,0x51,0x48,0x45,0x84,0xC0,0x74,0x06,0x89,0x91,0xA4,0x57,0x00,0x00,0xC3};
// Stage 6 (docs/re/worldmap-select-re.md §10). 0x84B544 (HUiLayout's update, the 返回 key): mov eax,[rbx+34h]; cmp eax,-1;
// jne; lea rax,[rdi+4524h]; jmp; movsxd rcx,[rdi+rax*4+4518h]; imul rax,rcx,0DD0h; add rax,0DBCh; add rax,rdi;
// test byte [rax],80h (the pressed mask's 返回 bit, merged or the screen's pad's)
const unsigned char kBackSig[]={0x8B,0x43,0x34,0x83,0xF8,0xFF,0x75,0x09,0x48,0x8D,0x87,0x24,0x45,0x00,0x00,0xEB,0x18,0x48,
    0x63,0x8C,0x87,0x18,0x45,0x00,0x00,0x48,0x69,0xC1,0xD0,0x0D,0x00,0x00,0x48,0x05,0xBC,0x0D,0x00,0x00,0x48,0x03,0xC7,0xF6,
    0x00,0x80};
// 0x8A4060 Agent_Object<HUiHQMissionSelect>::Invoke (vtable 0x1805398 slot 1) and its call 0x8A40E9:
// movsxd rcx,[rbp+20h]; mov rdx,r14; add rcx,rsi; call [rbp+18h] (the screen locked from the weak_ptr at +8, pmf +0x18)
const unsigned char kInvokeSig[]={0x48,0x89,0x6C,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x41,0x56,0x48,0x83,0xEC,0x30};
const unsigned char kInvokeCallSig[]={0x48,0x63,0x4D,0x20,0x49,0x8B,0xD6,0x48,0x03,0xCE,0xFF,0x55,0x18};
// 0xDC0A0: mov [rcx+4Ch],edx; test r8b,r8b; je; mov [rcx+57A8h],edx; ret (the difficulty's setter)
const unsigned char kDifficultySetSig[]={0x89,0x51,0x4C,0x45,0x84,0xC0,0x74,0x06,0x89,0x91,0xA8,0x57,0x00,0x00,0xC3};
// 0x88623E (the difficulty dialog's constructor): mov rax,[GS]; mov ecx,[rax+4Ch]; cmp byte [rax+300h],0
// The mission's look (docs/re/worldmap-select-re.md §12): 0xE0950 (GS+0x130, row) the row's column 7 (child 7, a number,
// rounded; 0 for a row out of range); 0x840A30 (row) reads it and posts it to HUiBG as UI message 0x14 (the background
// layer); 0x8406E0 (row, fade) the row's BGM (the same track again: nothing). 0x7B2860 (SeManager [EDF+0x20B2950], name,
// null) one stock UI sound by its name, as the vertical list's cursor move 0x83FA09 plays カーソル移動.
const unsigned char kThemeSig[]={0x40,0x53,0x48,0x83,0xEC,0x40,0x4C,0x8D,0x91,0xF0,0x00,0x00,0x00,0x44,0x8B,0xCA,0x49,0x8B,
                                 0x1A};
const unsigned char kLookSig[]={0x48,0x83,0xEC,0x28,0x8B,0xD1,0x48,0x8B,0x0D,0x53,0x1E,0x87,0x01,0x48,0x81,0xC1,0x30,0x01,
                                0x00,0x00,0xE8,0x07,0xFF,0x89,0xFF};
const unsigned char kBgmSig[]={0x48,0x8B,0xC4,0x48,0x89,0x58,0x10,0x48,0x89,0x70,0x18,0x55,0x57,0x41,0x56,0x48,0x8D,0x68,
                               0xA1,0x48,0x81,0xEC,0x90,0x00,0x00,0x00};
const unsigned char kSoundSig[]={0x40,0x53,0x56,0x57,0x48,0x81,0xEC,0xB0,0x00,0x00,0x00,0x48,0x8B,0x05};
const unsigned char kSoundCallSig[]={0x48,0x8B,0x0D,0x40,0x2F,0x87,0x01,0xE8,0x4B,0x2E,0xF7,0xFF};   // 0x83FA09: [SeManager], call
const unsigned char kDifficultyReadSig[]={0x48,0x8B,0x05,0x4B,0xC6,0x82,0x01,0x8B,0x48,0x4C,0x80,0xB8,0x00,0x03,0x00,0x00,0x00};
const Sig kSigs[]={{kUpdate,kUpdateSig,sizeof(kUpdateSig)},{kDraw,kDrawSig,sizeof(kDrawSig)},{kGone,kGoneSig,sizeof(kGoneSig)},
    {kFind,kFindSig,sizeof(kFindSig)},{0x7E999C,kShowSig,sizeof(kShowSig)},{kRowCount,kRowCountSig,sizeof(kRowCountSig)},
    {kChildIndex,kChildIndexSig,sizeof(kChildIndexSig)},{kNodeType,kNodeTypeSig,sizeof(kNodeTypeSig)},
    {kNodeCount,kNodeCountSig,sizeof(kNodeCountSig)},{kNodeText,kNodeTextSig,sizeof(kNodeTextSig)},
    {0xE0DAE,kKeyReadSig,sizeof(kKeyReadSig)},{0x8A2BC1,kCfgSig,sizeof(kCfgSig)},{0x8A85E8,kCursorSig,sizeof(kCursorSig)},
    {0x8A5029,kInputSig,sizeof(kInputSig)},{0x8A5303,kDtSig,sizeof(kDtSig)},{0x11A43EA,kExecSig,sizeof(kExecSig)},
    {0x113E90B,kViewportSig,sizeof(kViewportSig)},{0x113E928,kDeviceSig,sizeof(kDeviceSig)},
    {kFocus,kFocusSig,sizeof(kFocusSig)},{kConfirm,kConfirmSig,sizeof(kConfirmSig)},{kTextOf,kTextOfSig,sizeof(kTextOfSig)},
    {kNumber,kNumberSig,sizeof(kNumberSig)},{0x9591AF,kNotOpenSig,sizeof(kNotOpenSig)},{0x958A66,kTitleSig,sizeof(kTitleSig)},
    {0x8A26AA,kModeSig,sizeof(kModeSig)},{0x8A5371,kRepeatSig,sizeof(kRepeatSig)},{0xDC0B0,kCurrentSig,sizeof(kCurrentSig)},
    {kTransform,kTransformSig,sizeof(kTransformSig)},{0x84B544,kBackSig,sizeof(kBackSig)}};
// Stage 6's, each part checked on its own (a mismatch leaves that part out, not the map).
const Sig kDifficultySigs[]={{kSetDifficulty,kDifficultySetSig,sizeof(kDifficultySetSig)},
    {0x88623E,kDifficultyReadSig,sizeof(kDifficultyReadSig)}};
constexpr unsigned kTheme=0xE0950,kMissionLook=0x840A30,kMissionBgm=0x8406E0,kSound=0x7B2860;
constexpr std::size_t kSeManager=0x20B2950;
const Sig kThemeSigs[]={{kTheme,kThemeSig,sizeof(kThemeSig)}};
const Sig kLookSigs[]={{kMissionLook,kLookSig,sizeof(kLookSig)},{kMissionBgm,kBgmSig,sizeof(kBgmSig)}};
const Sig kSoundSigs[]={{kSound,kSoundSig,sizeof(kSoundSig)},{0x83FA09,kSoundCallSig,sizeof(kSoundCallSig)}};
// Mission completion medals in ModeSave (GS + 0x57AC + cls * 0x200 + row, bit 1u << diff for diff 0..4).
constexpr std::size_t kClearTable=0x57AC,kClearStride=0x200;
constexpr int kMaxMedalClasses=10;
// Offline difficulty dialog skip (verified static RE on EDF.dll 0x678CCB46):
// cbHQRequestMission (0x8A8120) is called via InvokeHook only in offline HQ; we commit GS+0x48/0x4C directly and fire
// the exact 0x8A7C00 parent-notify exit sequence so offline sortie launches in 1 click without the redundant popup.
constexpr unsigned kHqReqMission=0x8A8120,kSetMission=0xDC0B0,kWeakFromThis=0x811FC0,kMakeExitNotify=0x8A2DD0,
    kMapInsertInt=0x85190,kStartClose=0x7E2EB0,kFreeNotify=0x80DE90,kNotifyWrapVtable=0x17FE0D8;
constexpr std::size_t kScreenNameWstr=0x6B0,kParentCb=0x558;
const unsigned char kHqReqSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55};
const unsigned char kWeakFromThisSig[]={0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x4C,0x8B,0x41,0x10};
const unsigned char kMakeExitNotifySig[]={0x48,0x89,0x5C,0x24,0x10,0x48,0x89,0x6C,0x24,0x20,0x4C,0x89,0x44,0x24,0x18};
const unsigned char kMapInsertIntSig[]={0x48,0x89,0x5C,0x24,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55};
const unsigned char kStartCloseSig[]={0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x01,0x48,0x8B,0xD9,0xFF,0x50,0x38};
const unsigned char kFreeNotifySig[]={0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xF9,0x48,0x83,0xC1,0x68};
const unsigned char kNotifyWrapLeaSig[]={0x48,0x8D,0x05,0x33,0x60,0xF5,0x00};
const Sig kSkipDiffSigs[]={{kHqReqMission,kHqReqSig,sizeof(kHqReqSig)},{kWeakFromThis,kWeakFromThisSig,sizeof(kWeakFromThisSig)},
    {kMakeExitNotify,kMakeExitNotifySig,sizeof(kMakeExitNotifySig)},{kMapInsertInt,kMapInsertIntSig,sizeof(kMapInsertIntSig)},
    {kStartClose,kStartCloseSig,sizeof(kStartCloseSig)},{kFreeNotify,kFreeNotifySig,sizeof(kFreeNotifySig)},
    {0x8A809E,kNotifyWrapLeaSig,sizeof(kNotifyWrapLeaSig)}};
const Sig kLaunchSigs[]={{kInvoke,kInvokeSig,sizeof(kInvokeSig)},{0x8A40E9,kInvokeCallSig,sizeof(kInvokeCallSig)}};
template<std::size_t N> bool AllMatch(const Sig (&sigs)[N]) noexcept {
    for(const Sig& s:sigs)if(!Matches(s.rva,s.bytes,s.size))return false;
    return true;
}

using UpdateFn=std::uint64_t(__fastcall*)(unsigned char*,unsigned char*);
using DrawFn=std::uint64_t(__fastcall*)(unsigned char*,unsigned char*);
using GoneFn=void*(__fastcall*)(unsigned char*,unsigned);
UpdateFn nextUpdate=nullptr;
DrawFn nextDraw=nullptr;
GoneFn nextGone=nullptr;

// --- Game objects (MSVC std::shared_ptr / wstring as EDF.dll builds them; as room_ui.cpp) ---
struct ControlBlock { void** vtable; volatile long uses,weaks; };
struct Shared { void* object; ControlBlock* control; };
void Release(Shared& p) noexcept {
    ControlBlock* const c=p.control;
    p=Shared{};
    if(c && InterlockedDecrement(&c->uses)==0) {
        reinterpret_cast<void(__fastcall*)(ControlBlock*)>(c->vtable[0])(c);
        if(InterlockedDecrement(&c->weaks)==0)reinterpret_cast<void(__fastcall*)(ControlBlock*)>(c->vtable[1])(c);
    }
}
struct WideString { union { wchar_t text[8]; const wchar_t* ptr; }; std::uint64_t size,capacity; };
WideString Wide(const wchar_t* s) noexcept {
    WideString w{};
    w.size=std::wcslen(s);
    if(w.size<=7){std::memcpy(w.text,s,w.size*sizeof(wchar_t));w.capacity=7;}
    else{w.ptr=s;w.capacity=w.size;}   // the callee only reads it
    return w;
}
using FindFn=Shared*(__fastcall*)(unsigned char*,Shared*,const WideString*);
Shared Find(unsigned char* self,const wchar_t* name) noexcept {
    Shared s{};
    const WideString n=Wide(name);
    __try { reinterpret_cast<FindFn>(image+kFind)(self,&s,&n); } __except(EXCEPTION_EXECUTE_HANDLER){ s=Shared{}; }
    return s;
}
void Show(void* component,bool shown) noexcept {
    __try { static_cast<unsigned char*>(component)[kShown]=shown ? 1 : 0; } __except(EXCEPTION_EXECUTE_HANDLER){}
}
bool SetShown(unsigned char* self,const wchar_t* name,bool shown) noexcept {
    Shared c=Find(self,name);
    const bool found=c.object!=nullptr;
    if(found)Show(c.object,shown);
    Release(c);
    return found;
}
// The list and its scroll bar (docs/re/worldmap-select-re.md §2), and the decorative panel model in the screen's middle.
constexpr const wchar_t* kHidden[]={L"LeftButtonsBaseMSel",L"ScrollBarBase",L"Panel03_MissionSelect"};

// --- The list's key of a row (MISSIONLIST field 2, read as 0xE0D80 reads it) ---
struct Handle { const unsigned char* tree; std::uint32_t index,pad; };
static_assert(sizeof(Handle)==16,"the native SGO handle");
using IndexFn=std::uint32_t(__fastcall*)(const Handle*,std::uint32_t);
using TypeFn=int(__fastcall*)(const Handle*);
using TextFn=const wchar_t*(__fastcall*)(const Handle*);
// The display list's row under the cursor (-1: none), and that row's key (null: none).
int CursorRow(const unsigned char* self) noexcept {
    __try {
        const int cursor=*reinterpret_cast<const int*>(self+kCursor);
        const unsigned char* begin=*reinterpret_cast<unsigned char* const*>(self+kEntries);
        const unsigned char* end=*reinterpret_cast<unsigned char* const*>(self+kEntriesEnd);
        if(!begin || end<begin || cursor<0 || static_cast<std::size_t>(end-begin)/kEntrySize<=static_cast<std::size_t>(cursor))
            return -1;
        return *reinterpret_cast<const int*>(begin+static_cast<std::size_t>(cursor)*kEntrySize);
    } __except(EXCEPTION_EXECUTE_HANDLER){ return -1; }
}
// The display list's states (docs/re/mission-list-re.md 0x8A1530: 0 cleared, 1 open, 2 open branch, 3 shown locked) counted
// into n[4], the first locked entry's index in *locked (-1: none); false when the list is not readable.
bool CountStates(const unsigned char* self,int* n,int* locked) noexcept {
    n[0]=n[1]=n[2]=n[3]=0;
    *locked=-1;
    __try {
        const unsigned char* begin=*reinterpret_cast<unsigned char* const*>(self+kEntries);
        const unsigned char* end=*reinterpret_cast<unsigned char* const*>(self+kEntriesEnd);
        if(!begin || end<begin)return false;
        const std::size_t count=static_cast<std::size_t>(end-begin)/kEntrySize;
        for(std::size_t i=0;i<count;++i) {
            const int state=*reinterpret_cast<const int*>(begin+i*kEntrySize+8);
            if(state>=0 && state<=3)++n[state];
            if(state==3 && *locked<0)*locked=static_cast<int>(i);
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}
const wchar_t* RowKey(int row) noexcept {
    __try {
        unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGameStatus);
        if(!gs || row<0)return nullptr;
        unsigned char* const cfg=gs+kModeCfg;
        if(row>=reinterpret_cast<int(__fastcall*)(unsigned char*)>(image+kRowCount)(cfg))return nullptr;
        const Handle list=*reinterpret_cast<const Handle*>(cfg+kListDoc);
        if(!list.tree)return nullptr;
        const Handle line{list.tree,reinterpret_cast<IndexFn>(image+kChildIndex)(&list,static_cast<std::uint32_t>(row)),0};
        if(reinterpret_cast<TypeFn>(image+kNodeType)(&line)!=3 || reinterpret_cast<TypeFn>(image+kNodeCount)(&line)<=2)
            return nullptr;
        const Handle key{list.tree,reinterpret_cast<IndexFn>(image+kChildIndex)(&line,2),0};
        if(reinterpret_cast<TypeFn>(image+kNodeType)(&key)!=1)return nullptr;
        return reinterpret_cast<TextFn>(image+kNodeText)(&key);
    } __except(EXCEPTION_EXECUTE_HANDLER){ return nullptr; }
}
// A row's successors (MISSIONLIST field 3, docs/re/mission-list-re.md: row numbers, read as 0xE1900 reads them) into
// out; how many (0: none or not readable).
using NumberFn=double(__fastcall*)(const Handle*);
int Successors(int row,int* out,int capacity) noexcept {
    __try {
        unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGameStatus);
        if(!gs || row<0)return 0;
        unsigned char* const cfg=gs+kModeCfg;
        if(row>=reinterpret_cast<int(__fastcall*)(unsigned char*)>(image+kRowCount)(cfg))return 0;
        const Handle list=*reinterpret_cast<const Handle*>(cfg+kListDoc);
        if(!list.tree)return 0;
        const Handle line{list.tree,reinterpret_cast<IndexFn>(image+kChildIndex)(&list,static_cast<std::uint32_t>(row)),0};
        if(reinterpret_cast<TypeFn>(image+kNodeType)(&line)!=3 || reinterpret_cast<TypeFn>(image+kNodeCount)(&line)<=3)return 0;
        const Handle next{list.tree,reinterpret_cast<IndexFn>(image+kChildIndex)(&line,3),0};
        if(reinterpret_cast<TypeFn>(image+kNodeType)(&next)!=3)return 0;
        const int count=reinterpret_cast<TypeFn>(image+kNodeCount)(&next);
        int k=0;
        for(int i=0;i<count && k<capacity;++i) {
            const Handle n{list.tree,reinterpret_cast<IndexFn>(image+kChildIndex)(&next,static_cast<std::uint32_t>(i)),0};
            out[k++]=static_cast<int>(std::lround(reinterpret_cast<NumberFn>(image+kNumber)(&n)));
        }
        return k;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return 0; }
}
// The list's row count (0: not readable).
int RowCount() noexcept {
    __try {
        unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGameStatus);
        return gs ? reinterpret_cast<int(__fastcall*)(unsigned char*)>(image+kRowCount)(gs+kModeCfg) : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return 0; }
}
// A row's title copied into out (docs/re/worldmap-select-re.md §4: [GS]+0x248, the TXT list, row's child 0; no
// allocation, as 0x958A60 reads it); the caller keeps row < RowCount().
void Title(int row,wchar_t* out,std::size_t capacity) noexcept {
    out[0]=0;
    __try {
        const unsigned char* const gs=*reinterpret_cast<unsigned char* const*>(image+kGameStatus);
        const unsigned char* const n=gs ? *reinterpret_cast<const unsigned char* const*>(gs+kTitles) : nullptr;
        if(!n || row<0)return;
        const unsigned char* const c=n+*reinterpret_cast<const std::int32_t*>(n+8);
        const unsigned char* const r=c+12*static_cast<std::size_t>(row);
        const unsigned char* const a=r+*reinterpret_cast<const std::int32_t*>(r+8);
        const wchar_t* const title=reinterpret_cast<const wchar_t*>(a+*reinterpret_cast<const std::int32_t*>(a+8));
        wcsncpy_s(out,capacity,title,_TRUNCATE);
    } __except(EXCEPTION_EXECUTE_HANDLER){ out[0]=0; }
}
// The locked row's title (MissionSelect_NotOpenMissionTitle in the game's text table) copied into out.
void NotOpenTitle(wchar_t* out,std::size_t capacity) noexcept {
    out[0]=0;
    __try {
        void* const table=*reinterpret_cast<void**>(image+kTextTable);
        if(!table)return;
        const wchar_t* const text=reinterpret_cast<const wchar_t*(__fastcall*)(void*,const wchar_t*)>(image+kTextOf)(
            table,reinterpret_cast<const wchar_t*>(image+kNotOpenKey));
        if(text)wcsncpy_s(out,capacity,text,_TRUNCATE);
    } __except(EXCEPTION_EXECUTE_HANDLER){ out[0]=0; }
}
// The current mission row (GS+0x48; the select's cursor refresh rewrites it, so read before its first refresh).
int CurrentRow() noexcept {
    __try {
        const unsigned char* const gs=*reinterpret_cast<unsigned char* const*>(image+kGameStatus);
        return gs ? *reinterpret_cast<const int*>(gs+kCurrent) : -1;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return -1; }
}
int CursorIndex(const unsigned char* self) noexcept {
    __try { return *reinterpret_cast<const int*>(self+kCursor); } __except(EXCEPTION_EXECUTE_HANDLER){ return -1; }
}
// Its buttons confirmable (0: the room guest's view of the host's choice).
bool Confirmable(const unsigned char* self) noexcept {
    __try { return (self[kSelectMode]&1)!=0; } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}
// The native focus to entry i (the stock OnUpdate's layout update moves it; its focus callback then writes +0x778).
void Focus(unsigned char* self,int i) noexcept {
    __try { reinterpret_cast<void(__fastcall*)(unsigned char*,int)>(image+kFocus)(self+kButtons,i); }
    __except(EXCEPTION_EXECUTE_HANDLER){ Log("WORLDMAP the focus request faulted"); }
}
void Confirm(unsigned char* self) noexcept {
    __try { reinterpret_cast<void(__fastcall*)(unsigned char*,const void*)>(image+kConfirm)(self,nullptr); }
    __except(EXCEPTION_EXECUTE_HANDLER){ Log("WORLDMAP the stock confirm faulted"); }
}
unsigned RepeatMask(const unsigned char* ctx) noexcept {
    __try {
        const unsigned char* const input=*reinterpret_cast<const unsigned char* const*>(ctx+kCtxInput);
        return input ? *reinterpret_cast<const unsigned*>(input+kRepeat) : 0u;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return 0u; }
}

// --- The input devices ---
bool InFront() noexcept {
    DWORD pid=0;
    GetWindowThreadProcessId(edf::ForegroundWindow(),&pid);
    return pid==GetCurrentProcessId();
}
bool Down(int vk) noexcept { return (edf::AsyncKey(vk)&0x8000)!=0; }

std::atomic<int> wheel{0};            // WM_MOUSEWHEEL's delta since the UI thread last took it
// Until when (GetTickCount64) the wheel belongs to this select's map, lists or briefing, as its last frame saw it.
// A deadline, not a flag: a select whose frames stop (hidden under another menu,
// gone) gives the wheel back by itself.
std::atomic<unsigned long long> wheelToMapUntil{0};
constexpr unsigned long long kWheelHoldMs=250;
bool WheelToMap() noexcept { return GetTickCount64()<wheelToMapUntil.load(std::memory_order_relaxed); }
// The same for the typed characters (WM_CHAR: the list's search) while the select owns the input in front; they go
// on to the game as well.
std::atomic<unsigned long long> keysToMapUntil{0};
ime::TextInput textInput;   // the search box: its characters, the input method
HWND subclassed=nullptr;
WNDPROC prevProc=nullptr;
bool unicodeProc=true;
LRESULT CALLBACK WheelProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    const bool held=edf::InputHeld();   // the feedback box over it (feedback.cpp)
    const bool keysToMap=!held && GetTickCount64()<keysToMapUntil.load(std::memory_order_relaxed);
    if(!keysToMap && textInput.Opened())textInput.Open(w,false);   // the select's frames stopped with its box open
    LRESULT answer=0;
    if(textInput.Message(w,msg,wp,lp,&answer))return answer;
    if(msg==WM_MOUSEWHEEL && !held && WheelToMap()) {
        wheel.fetch_add(GET_WHEEL_DELTA_WPARAM(wp),std::memory_order_relaxed);
        return 0;   // the map's zoom, not the hidden list's scroll
    }
    if(msg==WM_CHAR && wp<0x10000 && keysToMap)textInput.Put(static_cast<wchar_t>(wp));
    return unicodeProc ? CallWindowProcW(prevProc,w,msg,wp,lp) : CallWindowProcA(prevProc,w,msg,wp,lp);
}
// The game's window (in front) subclassed for the wheel, once (map.cpp does the same for its own; the two chain).
void Subclass() noexcept {
    if(subclassed)return;
    const HWND w=edf::ForegroundWindow();
    DWORD pid=0;
    if(!w || !GetWindowThreadProcessId(w,&pid) || pid!=GetCurrentProcessId())return;
    unicodeProc=IsWindowUnicode(w)!=FALSE;
    prevProc=reinterpret_cast<WNDPROC>(unicodeProc ? GetWindowLongPtrW(w,GWLP_WNDPROC) : GetWindowLongPtrA(w,GWLP_WNDPROC));
    if(!prevProc)return;
    const LONG_PTR was=unicodeProc ? SetWindowLongPtrW(w,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&WheelProc))
                                   : SetWindowLongPtrA(w,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(&WheelProc));
    if(!was){Log("WORLDMAP the window's procedure could not be subclassed (%lu): no wheel zoom (LB / LT, Z / C, the stick)",GetLastError());return;}
    prevProc=reinterpret_cast<WNDPROC>(was);
    subclassed=w;
    Log("WORLDMAP window %p subclassed for the wheel",static_cast<void*>(w));
}

using XInputGetStateFn=DWORD(WINAPI*)(DWORD,XINPUT_STATE*);
XInputGetStateFn xinputGet=nullptr;
bool xinputTried=false;
DWORD padIndex=0;
ULONGLONG padSearchAt=0;
bool PadState(XINPUT_STATE* s) noexcept {
    if(!xinputTried) {
        xinputTried=true;
        HMODULE m=LoadLibraryW(L"xinput1_4.dll");
        if(!m)m=LoadLibraryW(L"xinput9_1_0.dll");
        if(m)xinputGet=reinterpret_cast<XInputGetStateFn>(GetProcAddress(m,"XInputGetState"));
    }
    // A background host's pad instead (edf/input_source.h).
    const auto get=edf::PadSource() ? reinterpret_cast<XInputGetStateFn>(edf::PadSource()) : xinputGet;
    if(!get)return false;
    if(get(padIndex,s)==ERROR_SUCCESS)return true;
    const ULONGLONG now=GetTickCount64();
    if(now-padSearchAt<2000)return false;
    padSearchAt=now;
    for(DWORD i=0;i<XUSER_MAX_COUNT;++i)if(get(i,s)==ERROR_SUCCESS){padIndex=i;return true;}
    return false;
}

// --- The tiles (opened once, kept) ---
TileStore* store=nullptr;   // never freed: its thread is not joined at the DLL's unload
enum class Tiles { untried, open, missing };
Tiles tiles=Tiles::untried;
bool OpenTiles() noexcept {
    if(tiles!=Tiles::untried)return tiles==Tiles::open;
    tiles=Tiles::missing;
    wchar_t path[MAX_PATH];
    const wchar_t* ini=ConfigPath();
    wchar_t* slash=nullptr;
    // <Mods>/Plugins/EDF6VehicleCrew.ini -> <Mods>/ + kTilesFile
    if(!ini || wcscpy_s(path,ini) || !(slash=wcsrchr(path,L'\\')))
        {Log("WORLDMAP the plugin's folder is not known: the mission select stays stock");return false;}
    *slash=0;
    if(!(slash=wcsrchr(path,L'\\'))){Log("WORLDMAP Mods not found above %ls: the mission select stays stock",path);return false;}
    slash[1]=0;
    if(wcscat_s(path,kTilesFile)){Log("WORLDMAP the tiles file's path is too long: the mission select stays stock");return false;}
    for(wchar_t* c=path;*c;++c)if(*c==L'/')*c=L'\\';
    store=new(std::nothrow) TileStore();
    if(!store || !store->Open(path,kTile,kTileLevels,kTilesFormat)) {
        Log("WORLDMAP %ls: %s: the mission select stays stock (the list)",path,store ? store->Why() : "out of memory");
        return false;
    }
    Log("WORLDMAP %ls open: %d tiles (%d levels of %d px)",path,store->Count(),kTileLevels,kTile);
    tiles=Tiles::open;
    return true;
}

// --- The select's rows as the map shows them (UI thread; read once a select, its list does not change while open) ---
constexpr int kMaxEntries=512;   // the display list (ModeSave's 512 rows at most; docs/re/mission-list-re.md)
constexpr int kMaxTargets=16;
constexpr std::size_t kTitleMost=64;
struct Rows {
    int n=0;
    int row[kMaxEntries]{},state[kMaxEntries]{},field5[kMaxEntries]{},place[kMaxEntries]{};
    // The left list's view of each entry (mission_list_logic.h Item: its state, title, place name).
    ml::Item items[kMaxEntries]{};
    wchar_t title[kMaxEntries][kTitleMost]{};   // a locked row's is the stock's MissionSelect_NotOpenMissionTitle
    int current=-1;          // the current mission's row (GS+0x48 before the select's first refresh), -1 none
    int currentEntry=-1;     // its display entry
    int currentPlace=-1;
    int targets[kMaxTargets]{};   // the places of its successors shown (the routes), each place's best state
    int targetState[kMaxTargets]{};
    int targetEntry[kMaxTargets]{};   // the successor of that best state (its marker the route's end)
    int targetCount=0;
    wchar_t notOpen[64]{};
};
Rows rows;

// Unknown keys logged once each (a list the plugin's table does not know: no pin).
std::uint32_t loggedKeys[64];
int loggedKeyCount=0;
void LogUnknownKey(int row,const wchar_t* key) noexcept {
    std::uint32_t h=2166136261u;
    for(const wchar_t* c=key;*c;++c)h=(h^static_cast<std::uint32_t>(*c))*16777619u;
    for(int i=0;i<loggedKeyCount;++i)if(loggedKeys[i]==h)return;
    if(loggedKeyCount<static_cast<int>(std::size(loggedKeys)))loggedKeys[loggedKeyCount++]=h;
    Log("WORLDMAP row %d (key %ls) has no place: no pin",row,key);
}
int LangIndex() noexcept {
    const int lang=static_cast<int>(hudtext::InUse());
    return lang>=0 && lang<hudtext::kLangs ? lang : 0;
}
const wchar_t* PlaceName(int place) noexcept { return place>=0 && place<kPlaceCount ? kPlaces[place].name[LangIndex()] : L""; }

void LoadRows(unsigned char* self) noexcept {
    Rows& r=rows;
    const int current=r.current;
    r=Rows{};
    r.current=current;
    __try {
        const unsigned char* begin=*reinterpret_cast<unsigned char* const*>(self+kEntries);
        const unsigned char* end=*reinterpret_cast<unsigned char* const*>(self+kEntriesEnd);
        if(begin && end>begin) {
            std::size_t count=static_cast<std::size_t>(end-begin)/kEntrySize;
            if(count>static_cast<std::size_t>(kMaxEntries))count=kMaxEntries;
            for(std::size_t i=0;i<count;++i) {
                const unsigned char* e=begin+i*kEntrySize;
                r.row[i]=*reinterpret_cast<const int*>(e);
                r.state[i]=*reinterpret_cast<const int*>(e+8);
                r.field5[i]=*reinterpret_cast<const int*>(e+0xC);
            }
            r.n=static_cast<int>(count);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){ r.n=0; }
    NotOpenTitle(r.notOpen,std::size(r.notOpen));
    const int total=RowCount();
    int unknown=0;
    for(int i=0;i<r.n;++i) {
        const wchar_t* key=RowKey(r.row[i]);
        r.place[i]=key ? PlaceOfKey(key) : -1;
        if(r.place[i]<0){++unknown;if(key)LogUnknownKey(r.row[i],key);}
        if(r.row[i]==r.current && r.currentEntry<0)r.currentEntry=i;
        // The title as the stock list shows it (a locked row's is MissionSelect_NotOpenMissionTitle), its † marks out.
        wchar_t* const t=r.title[i];
        if(r.state[i]==3)wcsncpy_s(t,kTitleMost,r.notOpen,_TRUNCATE);
        else if(r.row[i]<total)Title(r.row[i],t,kTitleMost);
        wchar_t* w=t;
        for(const wchar_t* c=t;*c;++c)if(*c!=static_cast<wchar_t>(0x2020))*w++=*c;
        *w=0;
        r.items[i]=ml::Item{r.state[i],t,PlaceName(r.place[i])};
    }
    bool seen[kPlaceCount]{};
    int places=0;
    for(int i=0;i<r.n;++i)if(r.place[i]>=0 && !seen[r.place[i]]){seen[r.place[i]]=true;++places;}
    if(r.currentEntry>=0)r.currentPlace=r.place[r.currentEntry];
    // The routes: the current mission's successors on the list (worldmap_logic.h RouteTargets, any shown state: see
    // there), by their places.
    static int stateOfRow[kMaxEntries];
    for(int i=0;i<kMaxEntries;++i)stateOfRow[i]=4;
    for(int i=0;i<r.n;++i)if(r.row[i]>=0 && r.row[i]<kMaxEntries)stateOfRow[r.row[i]]=r.state[i];
    int next[kMaxTargets],open[kMaxTargets];
    const int nextCount=r.current>=0 ? Successors(r.current,next,kMaxTargets) : 0;
    const int openCount=RouteTargets(r.current,next,nextCount,stateOfRow,total<kMaxEntries ? total : kMaxEntries,open,kMaxTargets,
                                     false);
    for(int i=0;i<openCount;++i) {
        int place=-1,entry=-1;
        for(int e=0;e<r.n;++e)if(r.row[e]==open[i]){place=r.place[e];entry=e;break;}
        if(place<0 || place==r.currentPlace)continue;
        const int state=stateOfRow[open[i]];
        int k=0;
        while(k<r.targetCount && r.targets[k]!=place)++k;
        if(k==r.targetCount){r.targets[r.targetCount]=place;r.targetEntry[r.targetCount]=entry;r.targetState[r.targetCount++]=state;}
        else if(StateRank(state)<StateRank(r.targetState[k])){r.targetState[k]=state;r.targetEntry[k]=entry;}
    }
    Log("WORLDMAP select %p: %d entries at %d places (%d entries without a place), current row %d (entry %d, place %ls), "
        "%d successors, %d shown, %d route places",static_cast<void*>(self),r.n,places,unknown,r.current,r.currentEntry,
        r.currentPlace>=0 ? kPlaces[r.currentPlace].id : L"-",nextCount,openCount,r.targetCount);
}
int EntryPlace(int entry) noexcept { return entry>=0 && entry<rows.n ? rows.place[entry] : -1; }

// A row's briefing (the TXT list's row, child 1: the start of the stock description; docs/re/worldmap-select-re.md §12),
// at most capacity - 1 characters, copied into out (empty: none / not readable). The raw SGO nodes (pylib/sgo.py: 12
// bytes {type, a, b}; 0 an array of a children at node + b, 3 a string of a characters at node + b), as Title reads them.
void Briefing(int row,wchar_t* out,std::size_t capacity) noexcept {
    out[0]=0;
    __try {
        const unsigned char* const gs=*reinterpret_cast<const unsigned char* const*>(image+kGameStatus);
        const unsigned char* const n=gs ? *reinterpret_cast<const unsigned char* const*>(gs+kTitles) : nullptr;
        if(!n || row<0)return;
        const unsigned char* const c=n+*reinterpret_cast<const std::int32_t*>(n+8);
        const unsigned char* const r=c+12*static_cast<std::size_t>(row);
        if(*reinterpret_cast<const std::int32_t*>(r)!=0 || *reinterpret_cast<const std::int32_t*>(r+4)<2)return;
        const unsigned char* const a=r+*reinterpret_cast<const std::int32_t*>(r+8);
        const unsigned char* const b=a+12;
        if(*reinterpret_cast<const std::int32_t*>(b)!=3)return;
        const std::int32_t length=*reinterpret_cast<const std::int32_t*>(b+4);
        if(length<=0)return;
        const wchar_t* const text=reinterpret_cast<const wchar_t*>(b+*reinterpret_cast<const std::uint32_t*>(b+8));
        std::size_t k=0;
        for(;k+1<capacity && k<static_cast<std::size_t>(length) && text[k];++k)out[k]=text[k];
        out[k]=0;
    } __except(EXCEPTION_EXECUTE_HANDLER){ out[0]=0; }
}

// The difficulty (GameStatus +0x4C, what the stock dialog focuses: 0x885DE0) and whether all five are open (+0x300:
// else EASY..HARD, the dialog hides ButtonHardest); -1 when not readable.
int ReadDifficulty(bool* all) noexcept {
    *all=false;
    __try {
        const unsigned char* const gs=*reinterpret_cast<const unsigned char* const*>(image+kGameStatus);
        if(!gs)return -1;
        *all=gs[kAllDifficulties]!=0;
        return *reinterpret_cast<const int*>(gs+kDifficulty);
    } __except(EXCEPTION_EXECUTE_HANDLER){ return -1; }
}
// The difficulty set as the dialog's result handler 0x8A76C0 sets it (0xDC0A0(GS, d, true): +0x4C and the save's copy).
void SetDifficulty(int d) noexcept {
    __try {
        unsigned char* const gs=*reinterpret_cast<unsigned char* const*>(image+kGameStatus);
        if(gs)reinterpret_cast<void(__fastcall*)(unsigned char*,int,bool)>(image+kSetDifficulty)(gs,d,true);
    } __except(EXCEPTION_EXECUTE_HANDLER){ Log("WORLDMAP the difficulty setter faulted"); }
}

// Real mission completion medals from ModeSave (GS + 0x57AC + cls * 0x200 + row, bits 0..4 = EASY..INFERNO).
int MedalClassCount() noexcept {
    const int n=wequip::ClassCount();
    return n>0 && n<=kMaxMedalClasses ? n : 4;
}
std::uint8_t ReadRowMedal(int cls,int row) noexcept {
    if(cls<0 || cls>=kMaxMedalClasses || row<0 || row>=static_cast<int>(kClearStride))return 0;
    __try {
        const unsigned char* const gs=*reinterpret_cast<const unsigned char* const*>(image+kGameStatus);
        if(!gs)return 0;
        return gs[kClearTable+static_cast<std::size_t>(cls)*kClearStride+static_cast<std::size_t>(row)]&0x1Fu;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return 0; }
}
// Returns 5-bit medal mask for `row` in current class (or all-classes combined where bit d means every class cleared d).
std::uint8_t RowMedalMask(int row,bool allClasses,int curCls,int clsCount,int outPerDiff[5]=nullptr) noexcept {
    if(outPerDiff)for(int d=0;d<5;++d)outPerDiff[d]=0;
    if(row<0 || row>=static_cast<int>(kClearStride))return 0;
    if(!allClasses && !outPerDiff)return ReadRowMedal(curCls>=0 ? curCls : 0,row);
    std::uint8_t allMask=0x1Fu;
    for(int c=0;c<clsCount;++c){
        const std::uint8_t m=ReadRowMedal(c,row);
        allMask&=m;
        if(outPerDiff)for(int d=0;d<5;++d)if(m&(1u<<d))++outPerDiff[d];
    }
    return allClasses ? allMask : ReadRowMedal(curCls>=0 ? curCls : 0,row);
}
// Overall completion rate in basis points (0..10000 = 0.00%..100.00%) across loaded rows x clsCount x 5 difficulties.
int ComputeCompletionBp(int rowCount,int clsCount) noexcept {
    if(rowCount<=0 || clsCount<=0)return 0;
    const int maxRows=rowCount<static_cast<int>(kClearStride) ? rowCount : static_cast<int>(kClearStride);
    int cleared=0;
    __try {
        const unsigned char* const gs=*reinterpret_cast<const unsigned char* const*>(image+kGameStatus);
        if(!gs)return 0;
        for(int c=0;c<clsCount;++c){
            const unsigned char* base=gs+kClearTable+static_cast<std::size_t>(c)*kClearStride;
            for(int r=0;r<maxRows;++r){
                const std::uint8_t m=base[r]&0x1Fu;
                for(int d=0;d<5;++d)if(m&(1u<<d))++cleared;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER){ return 0; }
    const int denom=maxRows*clsCount*5;
    return denom>0 ? (cleared*10000)/denom : 0;
}

// --- What the UI thread hands the draw (under shotLock) ---
constexpr int kShownLines=24;        // the list's lines on screen (kListTop..kListBottom of 34 / 62 px: about 20)
constexpr int kBriefingMost=600;
constexpr float kBriefSize=16.f,kBriefLine=22.f,kBriefBottom=ml::kDiffTop-44.f;
constexpr float BriefTop(bool confirmable) noexcept {
    return ml::kSidePanel.y0+ml::kWindowEdge.top+(confirmable ? 0.f : 26.f)+64.f;
}
constexpr int BriefRows(bool confirmable) noexcept {
    return static_cast<int>((kBriefBottom-BriefTop(confirmable))/kBriefLine);
}
static_assert(BriefRows(false)>0 && BriefRows(false)<=BriefRows(true));
constexpr std::size_t kPlaceMost=32;
struct ShotLine { bool heading; ml::Section section; int state; int missionNum; std::uint8_t medals; bool cursor; wchar_t title[kTitleMost]; wchar_t place[kPlaceMost]; };
// A marker on screen (Describe, worldmap_logic.h Gather): a gathered group's (count > 1: its count in it, named after
// its lead's place) or one mission's (its title; spread: one of a group's laid out round its centre); chosen / current:
// the cursor's / the current mission's in it. `matched`: matches current filter/search (false -> dimmed 25% alpha).
struct ShotMark { Pixel at; int state; int count; bool chosen,current,spread,matched,hovered; wchar_t label[kTitleMost]; };
constexpr int kShotMarks=192;
constexpr int kPackName=64;
struct Shot {
    bool strategyOn=false;
    bool on=false;
    unsigned char* select=nullptr;
    View view;
    Pixel pointer{-1.f,-1.f};
    bool pointerShown=false;
    // The buttons lit: the pointer's (hover: the mouse in use and dragging nothing; held: the button down since pressBox)
    // or the pad's (focusBox, buttons: chosen among with the D-pad).
    bool pad=false,hover=false,held=false,buttons=false;
    ml::Box pressBox{},focusBox{};
    bool chapterPrev=false,chapterNext=false,canLaunch=false;
    hudtext::Lang lang=hudtext::Lang::en;
    // The markers in the order their names are placed (the chosen, the current, open, cleared, locked); the current
    // mission's place and its marker, its routes' places and their ends' markers.
    int markCount=0;
    ShotMark marks[kShotMarks]{};
    int current=-1;
    Pixel fromAt{};
    int targetCount=0;
    int targets[kMaxTargets]{},targetState[kMaxTargets]{};
    Pixel targetAt[kMaxTargets]{};
    // The 任务包 chip (the current pack's name; shown to the one who picks, with packs to offer) and its menu: open,
    // from menuFirst of menuTotal, the cursor's row, the current pack's marked.
    bool packShown=false,menuOpen=false;
    wchar_t packName[kPackName]{};
    int menuCount=0,menuFirst=0,menuTotal=0,menuCursor=0;
    wchar_t menuName[ml::kPackRows][kPackName]{};
    bool menuCurrent[ml::kPackRows]{};
    // The top bar's filter and search; the list: its heading, its lines, more above / below.
    ml::Filter filter=ml::Filter::all;
    bool openHasAny=true;
    bool searchFocused=false;
    bool medalAllClasses=false;
    int completionBp=0, classCount=4, curClass=0;
    wchar_t search[ml::kSearchMost+1]{};
    wchar_t listHead[96]{};
    int lineCount=0;
    ShotLine line[kShownLines]{};
    bool moreAbove=false,moreBelow=false,listEmpty=false;
    // The right column: the cursor's mission.
    bool any=false;
    int state=0, sideMissionNum=0;
    std::uint8_t sideMedals=0;
    int sideClassCleared[5]{};
    int briefRows=0;
    int briefStart[BriefRows(true)]{},briefLength[BriefRows(true)]{};
    bool briefAbove=false,briefBelow=false;
    wchar_t sideLabel[96]{},sideTitle[kTitleMost]{},briefing[kBriefingMost]{};
    int difficulty=-1,difficulties=3;
    bool difficultyFree=false;   // changed here (else shown only: in a room, the room's settings; the code not as expected)
    bool online=false;
    int presetCount=0,launch=-1;
    bool remembered=false;       // the preset 出击 uses is the one remembered for this mission (else the one in force)
    wchar_t presetName[crew::armory::kPresetMost][24]{};
    // A start held for the generator (Launch): its line over 出击; failed: an error.
    wchar_t note[160]{};
    bool noteFailed=false;
    bool confirmable=false;      // 0: the room guest's view of the host's choice
    // The look of the cursor's mission (its column 7, ui_skin_logic.h ThemeOf): the colour set the pieces and the bars
    // are drawn in, the background layer the ocean's tone is taken from.
    uiskin::Theme theme{};
    // The stacked list (LayStack, docs/re/worldmap-select-re.md §12.4): where, its marker, its head, its rows shown (from stackFirst
    // of stackTotal), the cursor's / the pointer's row (-1 none); stackKey: Space / L3 does something (the cursor's
    // marker a gathered one, or the list open).
    bool stackOn=false,stackKey=false;
    StackBox stackBox{};
    Pixel stackAt{};
    int stackRows=0,stackFirst=0,stackTotal=0,stackCursor=-1;
    wchar_t stackHead[kTitleMost+16]{};
    struct StackRow { int state; bool current; wchar_t title[kTitleMost]; wchar_t place[kPlaceMost]; };
    StackRow stack[kStackRows]{};
};
SRWLOCK shotLock=SRWLOCK_INIT;
Shot shot;
std::unique_ptr<armory::View> strategyUi,strategyShot,strategyDraw;
// ...and what the draw hands back: the viewport and the target's size (the pointer's mapping, the sharpness).
using Geometry=worldmapui::Page;
Geometry geometry;
void Publish(const Shot& s) noexcept { AcquireSRWLockExclusive(&shotLock);shot=s;if(s.strategyOn)*strategyShot=*strategyUi;ReleaseSRWLockExclusive(&shotLock); }
void Read(Shot& s) noexcept { AcquireSRWLockShared(&shotLock);s=shot;if(s.strategyOn)*strategyDraw=*strategyShot;ReleaseSRWLockShared(&shotLock); }
Geometry ReadGeometry() noexcept { AcquireSRWLockShared(&shotLock);const Geometry g=geometry;ReleaseSRWLockShared(&shotLock);return g; }

// The base map's tiles on the device (render thread, under gpuLock): one immutable B8G8R8A8 texture each (no mip chain:
// worldmap_logic.h LevelFor draws the coarsest level whose pixels are no larger than the screen's, so a tile is shown
// between 1x and 2x minified, where a bilinear sample needs no mips), at most kCacheTiles of them (1350 x 1350 x 4 =
// 7.3 MB each), evicted by worldmap_logic.h Victim. Viewed in the target's colour space at upload (a tile is read as it
// is written): a target of the other space, or another device, drops them all.
constexpr int kCacheTiles=48;
class TileCache {
public:
    // Before the frame's tile calls (after the renderer's Begin).
    void Bind(gpu::Painter& paint) noexcept {
        ID3D11Device* const d=paint.Device();
        if(d!=device || paint.Srgb()!=srgb){tiles.clear();device=d;srgb=paint.Srgb();}
    }
    bool Has(int index) const noexcept {
        for(const Tile& t:tiles)if(t.index==index)return true;
        return false;
    }
    // `tile` as a texture. False: not made (no device, a failed device call, or the cache full of tiles that may not go).
    bool Upload(const TilePixels& tile,int level,unsigned frame) noexcept {
        if(!device || tile.w<=0 || tile.h<=0 ||
           tile.bgra.size()!=static_cast<std::size_t>(tile.w)*static_cast<std::size_t>(tile.h))return false;
        if(Has(tile.index))return true;
        std::size_t slot=tiles.size();
        if(tiles.size()>=static_cast<std::size_t>(kCacheTiles)) {
            int levels[kCacheTiles];
            unsigned used[kCacheTiles];
            const int n=kCacheTiles;
            for(int i=0;i<n;++i){levels[i]=tiles[static_cast<std::size_t>(i)].level;used[i]=tiles[static_cast<std::size_t>(i)].used;}
            const int victim=Victim(levels,used,n,frame);
            if(victim<0)return false;
            slot=static_cast<std::size_t>(victim);
        }
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
        view.Attach(gpu::MakeImage(device,tile.bgra.data(),tile.w,tile.h,srgb));
        if(!view)return false;
        Tile t{tile.index,level,frame,std::move(view)};
        try {
            if(slot<tiles.size())tiles[slot]=std::move(t);
            else tiles.push_back(std::move(t));
        } catch(...) { return false; }
        return true;
    }
    // The cached tile's (u0, v0)..(u1, v1) over the rectangle, marked drawn in `frame`.
    void Draw(gpu::Painter& paint,int index,float x0,float y0,float x1,float y1,float u0,float v0,float u1,float v1,
              unsigned frame) noexcept {
        for(Tile& t:tiles)
            if(t.index==index){t.used=frame;paint.Image(t.view.Get(),x0,y0,x1,y1,u0,v0,u1,v1,0xFFFFFFFFu);return;}
    }
    void Reset() noexcept { tiles.clear();device=nullptr; }
private:
    struct Tile { int index; int level; unsigned used; Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view; };
    std::vector<Tile> tiles;
    ID3D11Device* device=nullptr;   // compared only (the renderer holds it)
    bool srgb=false;
};

// --- The draw's state (render thread; the destructor takes gpuLock to release it) ---
std::mutex gpuLock;
gpu::Renderer* renderer=nullptr;            // never freed (no device calls at the DLL's unload)
uitext::Labels* labels=nullptr;       // the same
TileCache* cache=nullptr;              // the same
enum : int { kGpuUnknown, kGpuReady, kGpuBroken };
std::atomic<int> gpuState{kGpuUnknown};
unsigned frame=0;
bool failed[kTileCount]{};          // tiles whose JPEG did not decode: not asked again (logged once each)
bool geometryLogged=false;
Shot drawn;                         // the render thread's copy of this frame's shot

worldmapui::DrawHook drawHook=nullptr;
void* drawUser=nullptr;
worldmapui::UpdateHook updateHook=nullptr;
void* updateUser=nullptr;

// --- The UI thread's state ---
constexpr int kLineMost=kMaxEntries+ml::kSectionCount;   // a search shows the whole list in its three sections
enum class WheelTarget { none, globe, list, briefing, stack, packs };
struct Ui {
    strategy::Panel panel;
    strategy::InputFrame input;
    unsigned char* self=nullptr;   // the select followed (its destructor not run)
    bool hidden=false;             // the list's elements hidden by us
    bool started=false;            // the opening move begun (the map drawn once)
    View view,from,to;
    bool moving=false;
    float moveT=0.f,moveSeconds=1.f;
    ml::Mouse mouse;               // the left button
    bool lbWas=false,rbWas=false,r3Was=false,rKeyWas=false,fKeyWas=false;
    bool padLbWas=false,padRbWas=false,padXWas=false,padYWas=false,qWas=false,eWas=false,yWas=false;
    bool slashWas=false,enterWas=false,lbrackWas=false,rbrackWas=false,pgUpWas=false,pgDnWas=false;
    int lastClickEntry=-1;
    ULONGLONG lastClickMs=0;
    bool frontWas=false;           // the window in front (and ours to read) last frame
    rangeplace::Repeat pgUpHeld,pgDnHeld;
    // The buttons chosen among with the arrows / D-pad (X / F): the one in focus (none: off), its box as last seen. `pad`:
    // the device used last.
    ml::On focus{};
    ml::Box focusBox{};
    bool pad=false;
    WORD padWas=0;
    Pixel pointer{-1.f,-1.f},pointerWas{-1.f,-1.f};
    bool pointerShown=false;
    // The left list (mission_list_logic.h): the filter, the search typed, the cursor (its chapter and entry), the
    // list's first line on screen; the lines as last built (the mouse's hit test).
    ml::Filter filter=ml::Filter::all;
    bool searchFocused=false;
    bool medalAllClasses=false;
    int briefScroll=0;
    bool windowChecked=false;
    WheelTarget wheelTarget=WheelTarget::none;
    int wheelRemainder=0;
    int leaveTab=-1;   // when leaving via Unified Top Bar tab click: ask Armory to open this tab
    wchar_t search[ml::kSearchMost+1]{};
    ml::Cursor cur{};
    int listFirst=0;
    int lastStock=-1;                 // the stock cursor (+0x778) as last seen
    int lastPlace=-1;                 // the place the map last went to
    int focusing=-1,focusFrames=0;    // an entry asked of the native focus, frames waited for +0x778 to follow
    bool focusLogged=false;
    int confirm=-1;                   // the entry confirmed after the stock OnUpdate (a second click, 出击 clicked)
    // The 任务包 menu: the packs (pack_switch.cpp MissionPacks, read when the select opened), open, its cursor; Tab /
    // BACK as last seen; leave: a pack asked (1: the stock 返回 pressed in the input at the next frame that owns it;
    // 2: pressed, the select closing: none of the input to it or to us).
    MissionPack packs[16]{};
    int packCount=0;
    bool menuOpen=false;
    int menuCursor=0;
    bool tabWas=false,padBackWas=false;
    int leave=0;
    crew::armory::Presets ps; // the preset book's chips (armory_presets.h), read when the select opened
    // A start held for the generator (Launch): the entry confirmed, the last poll; the entry whose start was refused
    // for a failed generation (confirmed again: started with the files as they are); the line over 出击.
    int pending=-1,failedEntry=-1;
    ULONGLONG polled=0;
    wchar_t note[160]{};
    bool noteFailed=false;
    // The stacked list (docs/re/worldmap-select-re.md §12.4): open, the mission it follows (its group: StackGroup), its first row
    // shown, the cursor as it last saw it (moved off its missions: it closes); Space / L3 as last seen.
    bool stackOpen=false;
    int stackAnchor=-1,stackFirst=0,stackSeen=-1;
    bool spaceWas=false,padL3Was=false;
};
Ui ui;
bool InputPressed(const unsigned char* ctx,unsigned char bit) noexcept;
bool BackPressed(const unsigned char* ctx) noexcept { return InputPressed(ctx,kBackBit); }
ml::Line lines[kLineMost];   // UI thread only: the list's lines (ml::Build) as last built
int lineCount=0;
bool launchOk=false,difficultyOk=false,skipDiffOk=false;   // confirm callback / difficulty / offline skip checked at load
bool themeOk=false,lookOk=false,soundOk=false;   // InstallWorldMap's checks of kThemeSigs / kLookSigs / kSoundSigs
thread_local bool mapUpdatingStock=false;
using ListMouseFn=bool(__fastcall*)(void*);

// Behavior_Vertical tries the mouse first, then uses the navigation repeat mask when it returns false.
bool __fastcall VerticalListMouse(void* list) noexcept {
    return !mapUpdatingStock && reinterpret_cast<ListMouseFn>(image+kVerticalMouse)(list);
}
std::atomic<unsigned> selectGeneration{0};   // bumped by each select's destructor (GoneHook)
std::atomic<unsigned char*> gone{nullptr};   // the select whose destructor ran (set there, taken by the next frame)
constexpr float kOpeningSeconds=1.0f,kFollowSeconds=0.5f;

// Each element's shown flag; the first time for a select, which of them its layout has (the log).
void ShowList(unsigned char* self,bool shown,bool report=false) noexcept {
    int found=0;
    for(const wchar_t* name:kHidden) {
        const bool there=SetShown(self,name,shown);
        found+=there ? 1 : 0;
        if(report && !there)Log("WORLDMAP select %p: its layout has no %ls (left as it is)",static_cast<void*>(self),name);
    }
    if(report)Log("WORLDMAP select %p: %d of %d list elements hidden",static_cast<void*>(self),found,
                  static_cast<int>(std::size(kHidden)));
}

MapPoint PlacePoint(int place) noexcept { return Project(kPlaces[place].lat,kPlaces[place].lon); }
void MoveTo(const View& to,float seconds) noexcept {
    ui.from=ui.view;ui.to=to;ui.moving=true;ui.moveT=0.f;ui.moveSeconds=seconds;
}
// The view the map is going to (the end of a move) or at.
const View& Destination() noexcept { return ui.moving ? ui.to : ui.view; }

// The list rebuilt from the filter, the search and the cursor's chapter; its scroll kept to the cursor's line.
void Rebuild() noexcept {
    lineCount=ml::Build(rows.items,rows.n,ml::Query{ui.filter,ui.search,ui.cur.chapter},lines,kLineMost);
    const int at=ml::LineOf(lines,lineCount,ui.cur.entry);
    ui.listFirst=ml::Scroll(lines,lineCount,at>=0 ? at : 0,ui.listFirst);
}

// The rows read; the opening move: the whole Earth, then the current mission and where its open successors are (or
// every pin when there is no current mission on the list). The list opens on the stock cursor's mission.
void Start(unsigned char* self,const Screen& s) noexcept {
    LoadRows(self);
    MapPoint p[kPlaceCount];
    int n=0;
    if(rows.currentPlace>=0) {
        p[n++]=PlacePoint(rows.currentPlace);
        for(int i=0;i<rows.targetCount && n<kPlaceCount;++i)p[n++]=PlacePoint(rows.targets[i]);
    } else {
        bool seen[kPlaceCount]{};
        for(int i=0;i<rows.n && n<kPlaceCount;++i) {
            const int place=rows.place[i];
            if(place<0 || seen[place] || !Shown(rows.state[i]))continue;
            seen[place]=true;
            p[n++]=PlacePoint(place);
        }
    }
    ui.packCount=MissionPacks(ui.packs,static_cast<int>(std::size(ui.packs)));
    for(int i=0;i<ui.packCount;++i)
        if(ui.packs[i].current)
            Log("WORLDMAP select %p: %d mission packs in the 任务包 menu (mode %d, %ls, the current one)",static_cast<void*>(self),
                ui.packCount,ui.packs[i].mode,ui.packs[i].name);
    if(ui.packCount==0)Log("WORLDMAP select %p: no 任务包 menu (not an offline story mode, or no pack switch)",static_cast<void*>(self));
    const int cursor=CursorIndex(self);
    ui.lastStock=cursor;
    ui.cur=ml::Cursor{ml::ChapterOf(cursor>=0 ? cursor : 0),cursor};
    if(!ml::Show(rows.items,rows.n,ui.filter,ui.search,cursor,ui.cur))
        ui.cur=ml::Settle(rows.items,rows.n,ui.filter,ui.search,ui.cur,lines,kLineMost);
    Rebuild();
    ui.lastPlace=EntryPlace(ui.cur.entry);
    if(n==0) {
        ui.view=Whole(0.5f,s);
        ui.moving=false;
        Log("WORLDMAP select %p: no row has a place: the whole Earth",static_cast<void*>(self));
    } else {
        const View end=FrameIn(p,n,s);
        ui.view=Whole(p[0].u,s);
        MoveTo(end,kOpeningSeconds);
        Log("WORLDMAP select %p: opening on %d places (%ls first), zoom %.2f",static_cast<void*>(self),n,
            rows.currentPlace>=0 ? kPlaces[rows.currentPlace].id : L"every place",static_cast<double>(end.zoom));
    }
    ui.panel.snap=campaign::Read();
    ui.panel.active=ui.panel.snap.available && armoryui::LastTab()==armory::tabs::kBase;
    if(ui.panel.active){
        ui.panel.mission=ui.panel.snap.state.selected;
        ui.moving=false;
        ui.view=FramePlace(Project(35.53f,139.46f),s,1.6f,{932,514});
        Log("CAMPAIGN map opened mission=%d",ui.panel.mission);
    }
    ui.started=true;
}

// The search box in the window's client area: where the input method's own window goes.
POINT SearchBoxAt(const Geometry& g) noexcept {
    RECT client{};
    if(!subclassed || !GetClientRect(subclassed,&client))return POINT{};
    const ml::Box& b=ml::kSearchBox;
    const Pixel p=g.ToClient({b.x0,b.y1},static_cast<float>(client.right),static_cast<float>(client.bottom));
    return POINT{static_cast<LONG>(p.x),static_cast<LONG>(p.y)};
}
// The pointer in design units (the game in front, over its client area).
void ReadPointer(const Geometry& g) noexcept {
    ui.pointer=Pixel{-1.f,-1.f};
    ui.pointerShown=false;
    const HWND w=edf::ForegroundWindow();
    DWORD pid=0;
    if(!w || !GetWindowThreadProcessId(w,&pid) || pid!=GetCurrentProcessId())return;
    POINT p{};
    RECT client{};
    if(!GetCursorPos(&p) || !ScreenToClient(w,&p) || !GetClientRect(w,&client))return;
    ui.pointer=g.FromClient(static_cast<float>(p.x),static_cast<float>(p.y),
                            static_cast<float>(client.right),static_cast<float>(client.bottom));
    ui.pointerShown=OnScreen(ui.pointer,g.Screen());
}

// The markers as last laid out (UI thread: Describe each frame, at the view the shot is drawn at; a click's hit test).
struct Layout { Marker marks[kMaxEntries]; Group groups[kMaxEntries]; int count=0; bool spread=false; };
Layout lay;
int DistinctPlaces(int g) noexcept {
    if(g<0 || g>=lay.count)return 0;
    int places[64];
    int n=0;
    for(int i=0;i<rows.n && n<64;++i) {
        if(lay.marks[i].group!=g)continue;
        int k=0;
        while(k<n && places[k]!=rows.place[i])++k;
        if(k==n)places[n++]=rows.place[i];
    }
    return n;
}
void Lay(const View& v,const Screen& s) noexcept {
    static Pixel at[kMaxEntries];   // UI thread only
    static int used[kMaxEntries];
    for(int i=0;i<rows.n;++i)at[i]=rows.place[i]>=0 ? ToScreen(v,s,PlacePoint(rows.place[i])) : Pixel{-1.f,-1.f};
    // Keep same-place missions cleanly grouped at their real location (never explode 100+ Tokyo missions into a spiral).
    lay.spread=false;
    lay.count=Gather(rows.place,rows.state,at,rows.n,lay.spread,lay.marks,lay.groups,kMaxEntries,used);
}
// A gathered group clicked: the map zooms in on it until it splits (worldmap_logic.h SplitZoom; at most ExpandZoom,
// where every mission is its own marker).
void ZoomInto(int g,const Screen& s) noexcept {
    if(g<0 || g>=lay.count)return;
    const Group& gr=lay.groups[g];
    Pixel p[64];
    int places[64];
    int n=0;
    for(int i=0;i<rows.n && n<64;++i) {
        if(lay.marks[i].group!=g)continue;
        int k=0;
        while(k<n && places[k]!=rows.place[i])++k;
        if(k<n)continue;
        places[n]=rows.place[i];
        p[n++]=ToScreen(ui.view,s,PlacePoint(rows.place[i]));
    }
    View to=ui.view;
    to.zoom=SplitZoom(p,n,ui.view.zoom,ExpandZoom(s));
    to=CentreOn(to,FromScreen(ui.view,s,gr.at),s);
    MoveTo(to,kFollowSeconds);
    Log("WORLDMAP a gathered marker clicked (%d missions at %d places, %ls first): zoom %.2f -> %.2f",gr.count,n,
        rows.place[gr.lead]>=0 ? kPlaces[rows.place[gr.lead]].id : L"-",static_cast<double>(ui.view.zoom),
        static_cast<double>(to.zoom));
}
// The stacked list as laid out with the markers (UI thread: LayStack each frame after Lay; the next frame's clicks).
struct StackNow { bool on=false; int group=-1; int count=0; int cursor=-1; int first=0; StackBox box{}; int rows[kMaxEntries]{}; };
StackNow stackNow;
constexpr StackBox kStackArea{ml::kMapArea.x0,ml::kMapArea.y0,ml::kMapArea.x1,ml::kMapArea.y1};
void CloseStack(const char* why,bool sound) noexcept {
    if(!ui.stackOpen)return;
    ui.stackOpen=false;
    stackNow.on=false;
    if(sound)worldmapui::Sound(worldmapui::Se::cancel);
    Log("WORLDMAP the stacked list closed (%s)",why);
}
// Gathered group g's list opened, on the cursor's mission when it is one of them (else its first row).
void OpenStack(int g,const char* how) noexcept {
    if(g<0 || g>=lay.count || lay.groups[g].spread || lay.groups[g].count<2)return;
    static int order[kMaxEntries];   // UI thread only
    const int n=StackEntries(lay.marks,rows.state,rows.n,g,order,kMaxEntries);
    if(n<2)return;
    int anchor=order[0];
    for(int i=0;i<n;++i)if(order[i]==ui.cur.entry)anchor=order[i];
    ui.stackOpen=true;ui.stackAnchor=anchor;ui.stackFirst=0;ui.stackSeen=ui.cur.entry;
    worldmapui::Sound(worldmapui::Se::move);
    Log("WORLDMAP the stacked list opened (%s): %d missions, %ls first",how,n,
        rows.place[order[0]]>=0 ? kPlaces[rows.place[order[0]]].id : L"-");
}
// The list after this frame's layout: on its anchor's group (gone: closed), its rows, the cursor's among them (the
// cursor moved off them: closed), placed beside its marker clear of the chosen one.
void LayStack() noexcept {
    StackNow& k=stackNow;
    k.on=false;
    if(!ui.stackOpen)return;
    const int g=StackGroup(lay.marks,lay.groups,lay.count,rows.n,ui.stackAnchor,kStackArea);
    if(g<0){CloseStack("its marker split, spread or left the map",false);return;}
    k.group=g;
    k.count=StackEntries(lay.marks,rows.state,rows.n,g,k.rows,kMaxEntries);
    k.cursor=-1;
    for(int i=0;i<k.count;++i)if(k.rows[i]==ui.cur.entry)k.cursor=i;
    if(ui.cur.entry!=ui.stackSeen && k.cursor<0){CloseStack("the cursor left its missions",false);return;}
    ui.stackSeen=ui.cur.entry;
    if(k.cursor>=0)ui.stackAnchor=ui.cur.entry;   // (zoomed in until it splits: the cursor's half kept)
    ui.stackFirst=StackFirst(k.cursor,k.count,ui.stackFirst);
    k.first=ui.stackFirst;
    Pixel avoid{-1.f,-1.f};
    float avoidR=0.f;
    const int cg=ui.cur.entry>=0 && ui.cur.entry<rows.n ? lay.marks[ui.cur.entry].group : -1;
    if(cg>=0 && cg!=g) {
        avoid=lay.marks[ui.cur.entry].at;
        avoidR=(lay.groups[cg].spread ? kSpreadPin : lay.groups[cg].count>1 ? kGroupRadius : kPinRadius)+12.f;   // its ring
    }
    k.box=StackPlace(lay.groups[g].at,kGroupRadius+12.f,k.count,kStackArea,avoid,avoidR);
    k.on=true;
}
// The cursor to entry i: the native focus asked (it moves in the stock OnUpdate after this hook).
void Choose(unsigned char* self,int entry,const char* why) noexcept {
    if(entry<0 || entry>=rows.n)return;
    Focus(self,entry);
    ui.focusing=entry;
    ui.focusFrames=0;
    const wchar_t* const key=RowKey(rows.row[entry]);
    Log("WORLDMAP select %p: %s: entry %d (row %d, key %ls, %ls)",static_cast<void*>(self),why,entry,rows.row[entry],
        key ? key : L"-",rows.place[entry]>=0 ? kPlaces[rows.place[entry]].id : L"-");
}
// Our cursor set (the list shows its chapter; the stock focus asked when it is not there already).
void SetCursor(unsigned char* self,ml::Cursor c,const char* why) noexcept {
    if(c.entry!=ui.cur.entry)ui.briefScroll=0;
    ui.cur=c;
    Rebuild();
    if(c.entry>=0 && c.entry!=CursorIndex(self))Choose(self,c.entry,why);
}
// An entry chosen elsewhere (a marker, R3): the list shows it; one the filter or the search hides clears them.
void ChooseEntry(unsigned char* self,int entry,const char* why) noexcept {
    if(entry<0 || entry>=rows.n)return;
    ml::Cursor c{};
    if(!ml::Show(rows.items,rows.n,ui.filter,ui.search,entry,c)) {
        ui.filter=ml::Filter::all;ui.search[0]=0;
        ml::Show(rows.items,rows.n,ui.filter,ui.search,entry,c);
    }
    SetCursor(self,c,why);
}
// The filter or the search changed: the cursor kept when it still shows, else the nearest that does.
void Refilter(unsigned char* self,const char* why) noexcept {
    ml::Cursor c=ui.cur;
    if(ui.search[0]==0 && c.entry>=0)c.chapter=ml::ChapterOf(c.entry);
    c=ml::Settle(rows.items,rows.n,ui.filter,ui.search,c,lines,kLineMost);
    ui.listFirst=0;
    SetCursor(self,c,why);
}

// --- 本关出动 (the preset a mission starts with, loadout_preset.h [Missions]) ---
// The preset remembered for display entry `entry`, -1 none.
int RememberedOf(int entry) noexcept {
    if(entry<0 || entry>=rows.n)return -1;
    const wchar_t* const key=RowKey(rows.row[entry]);
    return key ? armorypresets::MissionPreset(key) : -1;
}
// Entry `entry` to start with preset `index` (the book written); clicking an already-bound preset unbinds it.
void Remember(unsigned char* self,int entry,int index,const char* how) noexcept {
    if(!Confirmable(self) || entry<0 || entry>=rows.n || index<0 || index>=ui.ps.count)return;
    const wchar_t* const key=RowKey(rows.row[entry]);
    if(!key)return;
    wchar_t why[160]{};
    if(RememberedOf(entry)==index){
        if(!armorypresets::ForgetMission(key,why,std::size(why)))
            Log("WORLDMAP 本关出动 of %ls not unbound (%s): %ls",key,how,why);
        else worldmapui::Sound(worldmapui::Se::cancel);
        return;
    }
    if(!armorypresets::RememberMission(key,index,why,std::size(why)))
        Log("WORLDMAP 本关出动 of %ls not remembered (%s): %ls",key,how,why);
    else worldmapui::Sound(worldmapui::Se::confirm);
}
void UnbindPreset(unsigned char* self,int entry,const char* how) noexcept {
    if(!Confirmable(self) || entry<0 || entry>=rows.n)return;
    const wchar_t* const key=RowKey(rows.row[entry]);
    if(!key)return;
    wchar_t why[160]{};
    if(!armorypresets::ForgetMission(key,why,std::size(why)))
        Log("WORLDMAP 本关出动 of %ls not unbound (%s): %ls",key,how,why);
    else worldmapui::Sound(worldmapui::Se::cancel);
}
void StepPreset(unsigned char* self,int dir,const char* how) noexcept {
    if(!Confirmable(self) || ui.cur.entry<0 || ui.cur.entry>=rows.n || ui.ps.count<=0)return;
    const int rem=RememberedOf(ui.cur.entry);
    // Cycle: -1 (follow current) -> 0 -> 1 -> ... -> count-1 -> -1
    int next=rem+dir;
    if(next<-1)next=ui.ps.count-1;
    else if(next>=ui.ps.count)next=-1;
    if(next<0)UnbindPreset(self,ui.cur.entry,how);
    else Remember(self,ui.cur.entry,next,how);
}
// The cursor's mission is being started (the stock confirm callback, or our click's confirm): its remembered preset
// switched in when it is not the one in force (armory_presets.h Apply: the ini's support keys, the player's weapons).
void StartWithPreset(unsigned char* self,const char* how) noexcept {
    const int cursor=CursorIndex(self);
    if(cursor<0 || cursor>=rows.n || !Enterable(rows.state[cursor]) || !Confirmable(self))return;
    const int want=RememberedOf(cursor);
    armorypresets::Fill(&ui.ps);
    if(want<0 || want>=ui.ps.count || want==ui.ps.current)return;
    crew::armory::Effects fx;
    fx.op=crew::armory::Op::switchTo;
    fx.index=want;
    wchar_t why[160]{};
    const bool ok=armorypresets::Apply(fx,why,std::size(why));
    armorypresets::Fill(&ui.ps);
    if(ok)roomsync::RoomSyncNudge();   // in a room the start gate reads the switched-in set's files at once
    if(ok)Log("WORLDMAP %s: row %d starts with preset %d (switched in)",how,rows.row[cursor],want+1);
    else Log("WORLDMAP %s: row %d: preset %d not switched in: %ls",how,rows.row[cursor],want+1,why);
}
// The cursor's mission confirmed (the stock confirm callback, our click's confirm): its preset switched in, then the
// generator asked: true when the start goes on now. While it runs the start is held (ui.pending: AfterStock starts it
// when the generator is done; the cursor moved, it is dropped); failed / no generator: not started, the error over
// 出击, and the same mission confirmed again starts with the files as they are (the player's choice, logged).
constexpr ULONGLONG kGenPollMs=500;
bool Launch(unsigned char* self,const char* how) noexcept {
    StartWithPreset(self,how);
    const int cursor=CursorIndex(self);
    if(cursor<0 || cursor>=rows.n || !Enterable(rows.state[cursor]) || !Confirmable(self))return true;   // the stock's own
    const GenerateStatus g=VariantGenerationStatus();
    ui.pending=-1;
    if(g.state==GenerateState::running) {
        ui.pending=cursor;ui.polled=GetTickCount64();
        _snwprintf_s(ui.note,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapLaunchWaiting),g.message);
        ui.noteFailed=false;
        Log("WORLDMAP %s: row %d held: the generator is running (%ls)",how,rows.row[cursor],g.message);
        return false;
    }
    if(g.state==GenerateState::failed || g.state==GenerateState::missing) {
        if(ui.failedEntry==cursor) {
            Log("WORLDMAP %s: row %d confirmed again after a failed generation (%ls): started with the files as they are",
                how,rows.row[cursor],g.message);
            ui.failedEntry=-1;ui.note[0]=0;
            return true;
        }
        ui.failedEntry=cursor;
        _snwprintf_s(ui.note,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapLaunchFailed),g.message);
        ui.noteFailed=true;
        Log("WORLDMAP %s: row %d not started: the generation %s (%ls)",how,rows.row[cursor],
            g.state==GenerateState::failed ? "failed" : "has no generator",g.message);
        return false;
    }
    ui.failedEntry=-1;ui.note[0]=0;
    return true;
}
// A held start (Launch) each frame after the stock OnUpdate: dropped when the cursor left it or the select cannot
// confirm; the generator polled; done, the start made (the direct confirm, as a click's).
void FollowPending(unsigned char* self) noexcept {
    if(ui.pending<0)return;
    const int cursor=CursorIndex(self);
    if(cursor!=ui.pending || !Confirmable(self)) {
        Log("WORLDMAP select %p: the held start of entry %d dropped (the cursor on %d)",static_cast<void*>(self),ui.pending,cursor);
        ui.pending=-1;ui.note[0]=0;
        return;
    }
    const ULONGLONG now=GetTickCount64();
    if(now-ui.polled<kGenPollMs)return;
    ui.polled=now;
    const GenerateStatus g=VariantGenerationStatus();
    if(g.state==GenerateState::running) {
        _snwprintf_s(ui.note,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapLaunchWaiting),g.message);
        return;
    }
    ui.pending=-1;
    if(g.state==GenerateState::failed || g.state==GenerateState::missing) {
        ui.failedEntry=cursor;
        _snwprintf_s(ui.note,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapLaunchFailed),g.message);
        ui.noteFailed=true;
        Log("WORLDMAP select %p: entry %d not started: the generation %s (%ls)",static_cast<void*>(self),cursor,
            g.state==GenerateState::failed ? "failed" : "has no generator",g.message);
        return;
    }
    ui.note[0]=0;
    Log("WORLDMAP select %p: the generator is done (%ls): entry %d started",static_cast<void*>(self),g.message,cursor);
    if(launchOk)roomsync::RoomSyncNudge();
    Confirm(self);
}

// --- The difficulty, chosen in place (the stock dialog still opens at 出击, on it) ---
// Changed here only by the one who starts the mission, out of a room (in one the room's settings decide: shown only).
bool DifficultyFree(const unsigned char* self) noexcept {
    return difficultyOk && Confirmable(self) && !crew::edf41net::Online();
}
void StepDifficultyBy(const unsigned char* self,int dir,const char* how) noexcept {
    if(!DifficultyFree(self))return;
    bool all=false;
    const int d=ReadDifficulty(&all);
    const int next=ml::StepDifficulty(d,dir,ml::DifficultyCount(all));
    if(next<0 || next==d)return;
    SetDifficulty(next);
    Log("WORLDMAP difficulty %d -> %d (%s)",d,next,how);
}
void PickDifficulty(const unsigned char* self,int d) noexcept {
    if(!DifficultyFree(self))return;
    bool all=false;
    const int was=ReadDifficulty(&all);
    if(d<0 || d>=ml::DifficultyCount(all) || d==was)return;
    SetDifficulty(d);
    Log("WORLDMAP difficulty %d -> %d (clicked)",was,d);
}

// The mouse over the screen's parts (design units; mission_list_logic.h's layout).
bool OverMap(Pixel p) noexcept {
    return ml::InBox(ml::kMapArea,p.x,p.y) && !(ui.menuOpen && ml::InBox(ml::PackMenuBox(ui.packCount),p.x,p.y));
}
bool OverList(Pixel p) noexcept { return ml::InBox(ml::kListPanel,p.x,p.y); }
bool OverSide(Pixel p) noexcept { return ml::InBox(ml::kSidePanel,p.x,p.y); }

bool OverStack(Pixel p) noexcept { return stackNow.on && ui.stackOpen && InStack(stackNow.box,p.x,p.y); }
// The chapter arrow in `dir` has a chapter to go to (none while a search lists them all).
bool CanStepChapter(int dir) noexcept {
    return ui.cur.entry>=0 && !ui.search[0] && ml::StepChapter(rows.items,rows.n,ui.filter,ui.cur.chapter,dir)!=ui.cur.chapter;
}
bool CanLaunch(const unsigned char* self) noexcept {
    return Confirmable(self) && ui.cur.entry>=0 && ui.cur.entry<rows.n && Enterable(rows.state[ui.cur.entry]);
}
// The buttons that do something now, in no particular order (a disabled one is none).
struct Pressable { ml::On on; ml::Box box; };
constexpr int kButtonMost=40;
int Buttons(const unsigned char* self,Pressable* out) noexcept {
    using ml::Spot;
    int n=0;
    const auto add=[&](Spot spot,int index,ml::Box b){if(n<kButtonMost)out[n++]=Pressable{ml::On{spot,index},b};};
    for(int i=0;i<4;++i)add(Spot::tab,i,ml::ShellTab(i));
    add(Spot::medal,0,ml::kMedalToggle);
    if(!Confirmable(self))return n;   // a room guest: the host chooses
    if(ui.packCount>0)add(Spot::packChip,0,ml::kPackChip);
    for(int i=0;i<ml::kFilterCount;++i)
        if(ml::FilterHasAny(rows.items,rows.n,static_cast<ml::Filter>(i)))add(Spot::chip,i,ml::FilterChip(i));
    add(Spot::searchBox,0,ml::kSearchBox);
    if(ui.search[0] || ui.searchFocused)add(Spot::searchClear,0,ml::kSearchClear);
    if(CanStepChapter(-1))add(Spot::chapterPrev,0,ml::kChapterPrev);
    if(CanStepChapter(1))add(Spot::chapterNext,0,ml::kChapterNext);
    if(DifficultyFree(self)) {
        bool all=false;
        ReadDifficulty(&all);
        for(int d=0;d<ml::DifficultyCount(all);++d)add(Spot::difficulty,d,ml::DifficultyBox(d));
    }
    if(ui.cur.entry>=0) {
        if(RememberedOf(ui.cur.entry)>=0)add(Spot::unbind,0,ml::kUnbindPreset);
        for(int i=0;i<ui.ps.count && i<crew::armory::kPresetMost;++i)add(Spot::preset,i,ml::PresetBox(i));
    }
    if(CanLaunch(self))add(Spot::launch,0,ml::kLaunchButton);
    return n;
}
// What the pointer is on, as drawn (topmost first); *box: a button's or row's.
ml::On SpotAt(const unsigned char* self,Pixel p,ml::Box* box) noexcept {
    using ml::Spot;
    *box=ml::Box{};
    if(!ui.pointerShown)return {};
    if(ui.menuOpen) {
        const ml::Box m=ml::PackMenuBox(ui.packCount);
        const int first=ml::PackFirst(ui.menuCursor,ui.packCount),row=ml::PackRowAt(m,ui.packCount-first,p.x,p.y);
        if(row>=0){*box=ml::PackRowBox(m,row);return ml::On{Spot::pack,first+row};}
        return ml::On{ml::InBox(m,p.x,p.y) ? Spot::stack : Spot::away,0};
    }
    if(OverStack(p)) {
        const int r=StackRowAt(stackNow.box,stackNow.count,stackNow.first,p.x,p.y);
        if(r<0 || !Confirmable(self))return ml::On{Spot::stack,0};
        const StackBox b=StackRowBox(stackNow.box,r-stackNow.first);
        *box=ml::Box{b.x0,b.y0,b.x1,b.y1};
        return ml::On{Spot::stackRow,stackNow.rows[r]};
    }
    Pressable b[kButtonMost];
    const int n=Buttons(self,b);
    for(int i=0;i<n;++i)if(ml::InBox(b[i].box,p.x,p.y)){*box=b[i].box;return b[i].on;}
    if(OverList(p)) {
        const int line=ml::RowAt(lines,lineCount,ui.listFirst,p.x,p.y);
        if(line<0 || !Confirmable(self))return ml::On{Spot::list,0};
        *box=ml::RowBox(ml::LineTop(lines,ui.listFirst,line));
        return ml::On{Spot::row,lines[line].entry};
    }
    if(OverSide(p))return ml::On{Spot::side,0};
    if(!OverMap(p))return {};
    int entry=-1,group=-1;
    if(!MarkerAt(p,lay.marks,rows.n,lay.groups,lay.count,&entry,&group))return ml::On{Spot::map,0};
    return entry>=0 ? ml::On{Spot::marker,entry} : ml::On{Spot::gathered,lay.groups[group].lead};
}
// A mission clicked (a list row, a marker): chosen; clicked twice within 450 ms, started (prevents accidental instant launch).
void EntryClick(unsigned char* self,int entry,const char* why) noexcept {
    const ULONGLONG now=GetTickCount64();
    if(entry==ui.cur.entry && ui.lastClickEntry==entry && now-ui.lastClickMs<=450ull && Confirmable(self) && entry==CursorIndex(self)) {
        ui.confirm=entry;ui.lastClickEntry=-1;
        return;
    }
    ui.lastClickEntry=entry;ui.lastClickMs=now;
    if(entry!=ui.cur.entry)ChooseEntry(self,entry,why);
}

struct Taken { bool used=false; bool chose=false; };
// --- The 任务包 menu (pack_switch.cpp: the packs the HQ's Q / E step through) ---
int CurrentPack() noexcept {
    for(int i=0;i<ui.packCount;++i)if(ui.packs[i].current)return i;
    return -1;
}
void OpenPackMenu(bool open,const char* how) noexcept {
    if(open==ui.menuOpen)return;
    ui.menuOpen=open;
    if(open){const int c=CurrentPack();ui.menuCursor=c>=0 ? c : 0;}
    Log("WORLDMAP the 任务包 menu %s (%s)",open ? "opened" : "closed",how);
}
// Pack i picked: the current one closes the menu; another asked of pack_switch.cpp, and the select left with its stock
// 返回 at the next frame (UpdateHook: the HQ under it switches at its frame that owns the input).
void PickPack(unsigned char* self,int i,const char* how) noexcept {
    if(i<0 || i>=ui.packCount)return;
    ui.menuOpen=false;
    const MissionPack& pk=ui.packs[i];
    if(pk.current){Log("WORLDMAP 任务包 %ls (mode %d, the current one) %s: the menu closed",pk.name,pk.mode,how);return;}
    if(!AskMissionPack(pk.mode))return;   // (pack_switch.cpp logs why)
    ui.leave=1;
    Log("WORLDMAP select %p: 任务包 %ls (mode %d) %s: the select closes with its stock 返回 for the switch",
        static_cast<void*>(self),pk.name,pk.mode,how);
}
// The menu's frame (open, the host's): up / down / the wheel its cursor, a row clicked or A / Enter picks, B / Esc or a
// click outside closes it. TakeInput handles cancel before dispatching here.
void PackMenuInput(unsigned char* self,const unsigned char* ctx,ml::On click,bool confirm,int notches) noexcept {
    const unsigned repeat=RepeatMask(ctx);
    const int step=(repeat&1u) ? -1 : (repeat&2u) ? 1 : 0;
    const int before=ui.menuCursor;
    if(step!=0)ui.menuCursor=ml::StepPack(ui.menuCursor,step,ui.packCount);
    if(notches!=0)ui.menuCursor=ml::StepPack(ui.menuCursor,-notches,ui.packCount);
    if(ui.menuCursor!=before)worldmapui::Sound(worldmapui::Se::move);
    if(click.spot==ml::Spot::pack) {
        worldmapui::Sound(worldmapui::Se::confirm);
        PickPack(self,click.index,"clicked");
    } else if(click.spot==ml::Spot::away) {
        worldmapui::Sound(worldmapui::Se::cancel);
        OpenPackMenu(false,"a click outside it");
    } else if(confirm) {
        worldmapui::Sound(worldmapui::Se::confirm);
        PickPack(self,ui.menuCursor,"A / Enter");
    }
}

// The search dropped (its text, its focus).
void ClearSearch(unsigned char* self,const char* why) noexcept {
    ui.search[0]=0;ui.searchFocused=false;
    Refilter(self,why);
    worldmapui::Sound(worldmapui::Se::cancel);
}
void StepChapterBy(unsigned char* self,int dir,const char* why) noexcept {
    if(!CanStepChapter(dir))return;
    SetCursor(self,ml::Chapter(rows.items,rows.n,ui.filter,ui.cur,dir,lines,kLineMost),why);
}
// A button pressed or a spot clicked (SpotAt's / Buttons': one that does something now).
void Act(unsigned char* self,ml::On on,const Screen& s) noexcept {
    using ml::Spot;
    switch(on.spot) {
    case Spot::tab:   // back to [房间] / [装备] / [装配]: the stock Back, then AskOpen
        ui.leaveTab=on.index==0 ? crew::armory::tabs::kRoom : on.index==1 ? crew::armory::tabs::kPlayer : on.index==2 ? crew::armory::tabs::kVehicle : crew::armory::tabs::kBase;
        ui.leave=1;
        worldmapui::Sound(worldmapui::Se::confirm);
        break;
    case Spot::medal: ui.medalAllClasses=!ui.medalAllClasses;worldmapui::Sound(worldmapui::Se::move);break;
    case Spot::searchClear: ClearSearch(self,"search cleared by x");break;
    case Spot::searchBox: ui.searchFocused=true;ui.focus={};worldmapui::Sound(worldmapui::Se::move);break;
    case Spot::packChip:
        OpenPackMenu(true,"its chip");
        worldmapui::Sound(worldmapui::Se::move);
        CloseStack("the 任务包 menu",false);
        break;
    case Spot::chip:
        if(static_cast<ml::Filter>(on.index)!=ui.filter) {
            ui.filter=static_cast<ml::Filter>(on.index);
            Refilter(self,"a filter chip");
            worldmapui::Sound(worldmapui::Se::move);
        }
        break;
    case Spot::chapterPrev: StepChapterBy(self,-1,"chapter prev");break;
    case Spot::chapterNext: StepChapterBy(self,1,"chapter next");break;
    case Spot::difficulty: PickDifficulty(self,on.index);break;
    case Spot::unbind: UnbindPreset(self,ui.cur.entry,"unbind");break;
    case Spot::preset: Remember(self,ui.cur.entry,on.index,"its button");break;
    case Spot::launch: ui.confirm=ui.cur.entry;break;
    case Spot::row: EntryClick(self,on.index,"a list row clicked");break;
    case Spot::stackRow:   // (the cursor's again: confirmed)
        if(on.index!=ui.cur.entry)ChooseEntry(self,on.index,"a stacked list row clicked");
        else if(on.index==CursorIndex(self))ui.confirm=on.index;
        break;
    case Spot::marker: if(Confirmable(self))EntryClick(self,on.index,"a marker clicked");break;
    case Spot::gathered: {   // several places: zoomed in to split them; one place: its stacked list opened / closed
        const int group=on.index>=0 && on.index<rows.n ? lay.marks[on.index].group : -1;
        if(DistinctPlaces(group)>1 && ui.view.zoom<MostZoom(s)*0.92f) {
            CloseStack("multi-place cluster clicked: zooming in",false);
            ZoomInto(group,s);
        } else if(ui.stackOpen && stackNow.on && stackNow.group==group)CloseStack("same marker clicked again",true);
        else OpenStack(group,"place marker clicked");
        break;
    }
    case Spot::map: CloseStack("a click on the map",true);break;
    default: break;
    }
}
// The buttons chosen among (ui.focus): kept on one that is there, moved by the arrows / D-pad.
void FollowFocus(const unsigned char* self,unsigned direction) noexcept {
    if(ui.focus.spot==ml::Spot::none)return;
    Pressable b[kButtonMost];
    ml::Box box[kButtonMost];
    const int n=Buttons(self,b);
    int at=-1;
    for(int i=0;i<n;++i){box[i]=b[i].box;if(ml::Same(b[i].on,ui.focus))at=i;}
    if(at<0)at=crew::focusnav::Nearest(box,n,ui.focusBox);
    using crew::focusnav::Dir;
    const int from=at;
    if(direction)at=crew::focusnav::Next(box,n,at,direction&1u ? Dir::up : direction&2u ? Dir::down : direction&kLeftBit ? Dir::left : Dir::right);
    if(at<0)return;
    if(at!=from)worldmapui::Sound(worldmapui::Se::move);
    ui.focus=b[at].on;ui.focusBox=b[at].box;
}

// This frame's input. The stock OnUpdate gets a copy whose up / down / left / right are taken out every frame (the list
// is ours: its cursor moves through Choose), its confirm too on a frame that chose (the focus lands in that OnUpdate);
// *used: none of it at all this frame (a click, a drag, the wheel, a stick, a zoom: the ctx's input null).
// ui.leave: UpdateHook passes only a stock 返回 to the select; explicit workspace changes also set leaveTab.
// Typing goes to the search while its box has the focus (a first character that is no command gives it that; Backspace
// goes back to a text left there). True: the text changed.
bool TypeSearch(const wchar_t* chars,int count,bool host) noexcept {
    bool changed=false;
    for(int i=0;i<count && host;++i) {
        if(!ui.searchFocused && chars[i]==L'/')continue;
        const ml::Typed k=ml::Classify(chars[i],ui.searchFocused || (chars[i]==0x08 && ui.search[0]));
        if(k==ml::Typed::append || k==ml::Typed::erase){
            ui.searchFocused=true;ui.focus={};
            changed=ml::Apply(ui.search,static_cast<int>(std::size(ui.search)),chars[i],k) || changed;
        }
    }
    return changed;
}
Taken TakeInput(unsigned char* self,const unsigned char* ctx,const Geometry& g,float dt,bool input) noexcept {
    const Screen s=g.Screen();
    Taken t;
    const bool front=InFront() && !MapHoldsKeys();   // (the mission's map view is never open over the select; the census)
    // A select can start in the background. Wait for its first foreground frame to bind the window.
    if(front && !ui.windowChecked){Subclass();ui.windowChecked=true;}
    ReadPointer(g);
    const bool overMap=ui.pointerShown && OverMap(ui.pointer);
    const bool overList=ui.pointerShown && OverList(ui.pointer);
    const bool overSide=ui.pointerShown && OverSide(ui.pointer);
    const bool overStack=ui.pointerShown && OverStack(ui.pointer);
    const bool active=input && front && !ui.leave;
    const WheelTarget target=!active || !ui.pointerShown ? WheelTarget::none : ui.menuOpen ? WheelTarget::packs :
        overStack ? WheelTarget::stack : overSide ? WheelTarget::briefing : overList ? WheelTarget::list :
        overMap ? WheelTarget::globe : WheelTarget::none;
    const unsigned long long hold=active ? GetTickCount64()+kWheelHoldMs : 0;
    wheelToMapUntil.store(target!=WheelTarget::none ? hold : 0,std::memory_order_relaxed);
    keysToMapUntil.store(hold,std::memory_order_relaxed);
    const int delta=wheel.exchange(0);
    // Only the globe accepts fractional ticks directly. A partial list step cannot carry
    // into another panel or across a loss of focus.
    if(ui.wheelTarget!=target){ui.wheelTarget=target;ui.wheelRemainder=0;}
    int notches=0;
    if(target!=WheelTarget::none && target!=WheelTarget::globe) {
        const auto sum=static_cast<long long>(delta)+ui.wheelRemainder;
        notches=static_cast<int>(sum/WHEEL_DELTA);
        ui.wheelRemainder=static_cast<int>(sum%WHEEL_DELTA);
    }
    wchar_t chars[ime::kTypedMost];
    const int charCount=textInput.Take(chars,true);
    const bool boxOpen=active && ui.searchFocused && !ui.menuOpen;
    textInput.Open(subclassed,boxOpen,SearchBoxAt(g));
    bool keyDown=false;
    for(const int vk:{VK_RETURN,VK_ESCAPE,VK_BACK,VK_UP,VK_DOWN,VK_LEFT,VK_RIGHT,VK_TAB,VK_OEM_2,VK_PRIOR,VK_NEXT,VK_DELETE,VK_SPACE})
        keyDown=keyDown || (front && Down(vk));
    const bool imeKeys=textInput.Holds(boxOpen,keyDown);   // the keyboard is the input method's (ime_gate.h)
    XINPUT_STATE pad{};
    const bool havePad=(front || edf::PadSource()) && PadState(&pad);
    const WORD buttons=havePad ? pad.Gamepad.wButtons : 0;
    const bool r3=(buttons&XINPUT_GAMEPAD_RIGHT_THUMB)!=0,padLb=(buttons&XINPUT_GAMEPAD_LEFT_SHOULDER)!=0,
               padRb=(buttons&XINPUT_GAMEPAD_RIGHT_SHOULDER)!=0,padX=(buttons&XINPUT_GAMEPAD_X)!=0,
               padY=(buttons&XINPUT_GAMEPAD_Y)!=0,padBack=(buttons&XINPUT_GAMEPAD_BACK)!=0;
    const bool rKey=front && Down('R'),fKey=front && Down('F'),qKey=front && Down('Q'),eKey=front && Down('E'),yKey=front && Down('Y'),
               tabKey=front && Down(VK_TAB),slashKey=front && Down(VK_OEM_2),enterKey=front && Down(VK_RETURN),
               lbrackKey=front && Down(VK_OEM_4),rbrackKey=front && Down(VK_OEM_6),
               pgUpKey=front && Down(VK_PRIOR),pgDnKey=front && Down(VK_NEXT),
               spaceKey=front && Down(VK_SPACE),padL3=(buttons&XINPUT_GAMEPAD_LEFT_THUMB)!=0;
    const bool lb=front && Down(VK_LBUTTON),rb=front && Down(VK_RBUTTON);
    struct Edges { bool lb,rb,r3,rKey,fKey,padLb,padRb,padX,padY,qKey,eKey,yKey,tabKey,padBack,spaceKey,padL3,slashKey,enterKey,lbrackKey,rbrackKey,pgUpKey,pgDnKey; };
    Edges was{ui.lbWas,ui.rbWas,ui.r3Was,ui.rKeyWas,ui.fKeyWas,ui.padLbWas,ui.padRbWas,ui.padXWas,ui.padYWas,ui.qWas,ui.eWas,ui.yWas,
                    ui.tabWas,ui.padBackWas,ui.spaceWas,ui.padL3Was,ui.slashWas,ui.enterWas,ui.lbrackWas,ui.rbrackWas,ui.pgUpWas,ui.pgDnWas};
    ui.lbWas=lb;ui.rbWas=rb;ui.r3Was=r3;ui.rKeyWas=rKey;ui.fKeyWas=fKey;ui.padLbWas=padLb;ui.padRbWas=padRb;ui.padXWas=padX;ui.padYWas=padY;
    ui.qWas=qKey;ui.eWas=eKey;ui.yWas=yKey;ui.tabWas=tabKey;ui.padBackWas=padBack;ui.spaceWas=spaceKey;ui.padL3Was=padL3;
    ui.slashWas=slashKey;ui.enterWas=enterKey;ui.lbrackWas=lbrackKey;ui.rbrackWas=rbrackKey;ui.pgUpWas=pgUpKey;ui.pgDnWas=pgDnKey;
    // A key counts alone (Alt+Tab, Ctrl+R are not the screen's), and nothing held as the window came to the front is a press.
    const bool altEnter=enterKey && Down(VK_MENU);
    if(!front || !ui.frontWas || imeKeys || Down(VK_CONTROL) || Down(VK_MENU))
        was.rKey=was.fKey=was.qKey=was.eKey=was.yKey=was.tabKey=was.spaceKey=was.slashKey=was.enterKey=was.lbrackKey=was.rbrackKey=
            was.pgUpKey=was.pgDnKey=true;
    if(!ui.frontWas)was.lb=was.rb=true;
    ui.frontWas=front;
    // The device used last.
    {
        const float mx=ui.pointer.x-ui.pointerWas.x,my=ui.pointer.y-ui.pointerWas.y;
        const bool moved=ui.pointerShown && mx*mx+my*my>4.f;
        if(moved)ui.pointerWas=ui.pointer;
        const bool key=rKey || fKey || qKey || eKey || yKey || tabKey || slashKey || enterKey || lbrackKey || rbrackKey || pgUpKey || pgDnKey ||
            spaceKey || charCount>0 || (front && (Down(VK_UP) || Down(VK_DOWN) || Down(VK_LEFT) || Down(VK_RIGHT) || Down(VK_ESCAPE) ||
                                                  Down('W') || Down('S') || Down('A') || Down('D')));
        const bool stick=havePad && (Stick(pad.Gamepad.sThumbLX)!=0.f || Stick(pad.Gamepad.sThumbLY)!=0.f ||
                                     Stick(pad.Gamepad.sThumbRX)!=0.f || Stick(pad.Gamepad.sThumbRY)!=0.f ||
                                     pad.Gamepad.bLeftTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD ||
                                     pad.Gamepad.bRightTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD);
        if((front && moved) || lb || rb || delta || key)ui.pad=false;
        else if((buttons & ~ui.padWas)!=0 || stick)ui.pad=true;
        ui.padWas=buttons;
    }
    if(!input || !front || !ui.pointerShown)ui.mouse={};
    if(!input)return t;
    if(ui.leave)return t;   // the select closing (UpdateHook)
    if(ui.panel.active){
        const auto dir=menupad::Direction(RepeatMask(ctx));
        ui.panel.pad=ui.pad;
        ui.input={ui.pointer,ui.pointerShown,lb,lb && !was.lb,
            !lb && !was.lb && !altEnter && InputPressed(ctx,kConfirmBit),BackPressed(ctx) || (rb && !was.rb),
            (spaceKey && !was.spaceKey) || (padL3 && !was.padL3),
            (dir&kLeftBit)?-1:(dir&kRightBit)?1:0,(dir&1u)?-1:(dir&2u)?1:0,
            ((qKey && !was.qKey) || (padLb && !was.padLb))?-1:((eKey && !was.eKey) || (padRb && !was.padRb))?1:0,delta};
        return t;
    }
    if(altEnter)t.used=true;
    const bool host=Confirmable(self);   // 0: a room guest, shown the host's choice (nothing chosen here)
    const int stockBefore=CursorIndex(self);
    const int chosenBefore=ui.cur.entry;
    bool allBefore=false;
    const int difficultyBefore=ReadDifficulty(&allBefore);
    // The input method has the keyboard: what it gives goes into the box, and none of its keys does anything else.
    if(imeKeys && !lb && !was.lb && !rb && !was.rb) {
        if(TypeSearch(chars,charCount,host))Refilter(self,"the search typed");
        t.used=true;
        return t;
    }
    // Tab / BACK: the 任务包 menu (the one who picks, out of a room: MissionPacks offers none in one). While it is open
    // it has the input (PackMenuInput).
    const bool packKey=(tabKey && !was.tabKey) || (padBack && !was.padBack);
    if(packKey && host && ui.packCount>0) {
        OpenPackMenu(!ui.menuOpen,tabKey ? "Tab" : "BACK");
        worldmapui::Sound(ui.menuOpen ? worldmapui::Se::move : worldmapui::Se::cancel);
        CloseStack("the 任务包 menu",false);
        ui.mouse={};
        t.used=true;
        return t;
    }
    if(ui.menuOpen && (!host || ui.packCount<=0))OpenPackMenu(false,"no packs to pick");
    // Resolve one layer per cancel. Read Esc/B once through the game's pressed mask, so the
    // async keyboard poll cannot clear a search one frame before the same stock press exits.
    if(!was.rb && (rb || BackPressed(ctx))) {
        ui.mouse={};
        if(ui.menuOpen) {
            OpenPackMenu(false,"cancel");
            worldmapui::Sound(worldmapui::Se::cancel);
        } else if(ui.focus.spot!=ml::Spot::none) {
            ui.focus={};
            worldmapui::Sound(worldmapui::Se::cancel);
        } else if(ui.stackOpen)CloseStack("cancel",true);
        else if(ui.searchFocused || ui.search[0]) {
            ClearSearch(self,"the search cleared");
        } else {
            // Do not request the armory here: its own offline Back opens this map.
            ui.leave=1;
        }
        t.used=true;
        return t;
    }
    ml::Box spotBox{};
    const ml::On spot=SpotAt(self,ui.pointer,&spotBox);
    if(ui.pointerShown && lb && !was.lb)ui.focus={};
    float dragX=0.f,dragY=0.f;
    if(ui.menuOpen) {
        // A mouse gesture owns press through release. A merged confirm from that gesture
        // must not pick the preselected pack. Keep the hidden layout out of the entire popup.
        const ml::On click=ui.mouse.Step(lb,was.lb,spot,ui.pointer.x,ui.pointer.y,&dragX,&dragY);
        const bool confirm=!lb && !was.lb && !altEnter && InputPressed(ctx,kConfirmBit);
        PackMenuInput(self,ctx,click,confirm,notches);
        t.used=true;
        return t;
    }
    // '/' focuses search box explicitly (unlocks WASDQER even before first char is typed)
    if(host && !ui.searchFocused && slashKey && !was.slashKey){
        ui.focus={};
        ui.searchFocused=true;
        worldmapui::Sound(worldmapui::Se::move);
        t.used=true;
        return t;
    }
    // Enter while focused in search box commits search text and exits typing mode
    if(ui.searchFocused && enterKey && !was.enterKey){
        ui.searchFocused=false;
        worldmapui::Sound(worldmapui::Se::confirm);
        t.used=true;
        return t;
    }
    const bool searchChanged=TypeSearch(chars,charCount,host);
    const bool searching=ui.searchFocused;
    // Y (gamepad or keyboard when not typing): visibly toggles medal scope between Current Class and All Classes!
    if((padY && !was.padY) || (!searching && yKey && !was.yKey)){
        ui.medalAllClasses=!ui.medalAllClasses;
        worldmapui::Sound(worldmapui::Se::move);
    }
    // '[' / ']' (when not typing & host): step mission preset binding cleanly via keyboard
    if(host && !searching){
        if(lbrackKey && !was.lbrackKey)StepPreset(self,-1,"[");
        if(rbrackKey && !was.rbrackKey)StepPreset(self,1,"]");
    }
    // Up / down (the stock's repeat mask: the d-pad, the stick, the arrows, W / S): the cursor through the list; left /
    // right and X: the difficulty. While typing, W / S / A / D are letters, not steps.
    const unsigned direction=crew::menupad::Direction(RepeatMask(ctx));
    const bool lettersHeld=searching && front && (Down('W') || Down('S') || Down('A') || Down('D'));
    int step=(direction&1u) ? -1 : (direction&2u) ? 1 : 0;
    int side=(direction&kLeftBit) ? -1 : (direction&kRightBit) ? 1 : 0;
    if(lettersHeld){step=0;side=0;}
    // X / F: the screen's buttons chosen among (on 出击 first); the arrows / D-pad then move from button to button, A / Enter
    // presses one.
    if((padX && !was.padX) || (!searching && fKey && !was.fKey)) {
        if(ui.focus.spot!=ml::Spot::none)ui.focus={};
        else {
            ui.searchFocused=false;
            ui.focus=ml::On{ml::Spot::launch,0};ui.focusBox=ml::kLaunchButton;
        }
        worldmapui::Sound(worldmapui::Se::move);
        FollowFocus(self,0);
    } else if(ui.focus.spot!=ml::Spot::none) {
        FollowFocus(self,lettersHeld ? 0u : direction);
        step=side=0;
        t.used=true;
        if(!lb && !was.lb && !altEnter && InputPressed(ctx,kConfirmBit)) {
            Act(self,ui.focus,s);
            FollowFocus(self,0);
            if(ui.leave)return t;
        }
    }
    // Space / L3 (Space only while nothing is typed): the cursor's gathered marker's stacked list opened / closed.
    if(host && ((!searching && spaceKey && !was.spaceKey) || (padL3 && !was.padL3))) {
        if(ui.stackOpen)CloseStack("Space / L3",true);
        else if(ui.cur.entry>=0 && ui.cur.entry<rows.n)OpenStack(lay.marks[ui.cur.entry].group,"Space / L3");
    }
    // While the stacked list is open, up / down step through its rows (the cursor's own: the left list follows).
    if(host && stackNow.on && ui.stackOpen && step!=0 && !searchChanged) {
        const int r=StackStep(stackNow.cursor,step,stackNow.count);
        if(r>=0)ChooseEntry(self,stackNow.rows[r],"the stacked list");
        step=0;
    }
    if(host) {
        if(searchChanged)Refilter(self,"the search typed");
        if(step!=0)SetCursor(self,ml::Move(rows.items,rows.n,ui.filter,ui.search,ui.cur,step,lines,kLineMost),
                             step<0 ? "up" : "down");
        if(side!=0)StepDifficultyBy(self,side,side<0 ? "left" : "right");
        // PgUp / PgDn: step chapters (Q/E and LB/RB switch top workspaces consistently with Armory!).
        // (held, they repeat)
        const ULONGLONG now=GetTickCount64();
        const bool on=!searching && !Down(VK_CONTROL) && !Down(VK_MENU);
        if(rangeplace::Repeats(ui.pgUpHeld,on && pgUpKey,was.pgUpKey,now))StepChapterBy(self,-1,"PgUp");
        if(rangeplace::Repeats(ui.pgDnHeld,on && pgDnKey,was.pgDnKey,now))StepChapterBy(self,1,"PgDn");
    }
    // Unified Q / E (LB / RB) workspace switching: Q/LB -> [装配], E/RB -> [房间/加入房间]
    if(!searching){
        const int wsStep=(padLb && !was.padLb ? -1 : 0)+(padRb && !was.padRb ? 1 : 0)+
                         (qKey && !was.qKey ? -1 : 0)+(eKey && !was.eKey ? 1 : 0);
        if(wsStep!=0){
            ui.leaveTab=wsStep<0 ? crew::armory::tabs::kBase : crew::armory::tabs::kRoom;
            ui.leave=1;
            worldmapui::Sound(worldmapui::Se::confirm);
            t.used=true;
            return t;
        }
    }
    // The mouse.
    const Pixel p=ui.pointer;
    if(lb && !was.lb) {
        t.used=true;
        if(ui.pointerShown && spot.spot!=ml::Spot::searchBox && spot.spot!=ml::Spot::searchClear)ui.searchFocused=false;
    } else if(lb)t.used=true;   // a button held (the stock list's buttons are hidden: none of their presses)
    const ml::On clicked=ui.mouse.Step(lb,was.lb,spot,p.x,p.y,&dragX,&dragY);
    if(ui.mouse.dragging && (dragX!=0.f || dragY!=0.f)){Pan(ui.view,s,dragX,dragY);ui.moving=false;}
    if(clicked.spot!=ml::Spot::none) {
        t.used=true;
        Act(self,clicked,s);
        if(ui.leave)return t;
    }
    if(rb || was.rb || was.lb)t.used=true;   // keep button releases away from the hidden list
    if(delta && target!=WheelTarget::none) {
        t.used=true;
        if(target==WheelTarget::globe) {
            ZoomAt(ui.view,s,p,WheelZoom(delta));
            ui.moving=false;
        } else if(target==WheelTarget::briefing) {
            ui.briefScroll-=notches;   // clamped in Describe against this frame's wrapped text
        } else if(host && notches && target==WheelTarget::stack && stackNow.count>0) {
            const int from=stackNow.cursor>=0 ? stackNow.cursor : (notches>0 ? stackNow.count : -1);
            const int r=std::clamp(from-notches,0,stackNow.count-1);
            ChooseEntry(self,stackNow.rows[r],"the wheel on the stacked list");
        } else if(host && notches && target==WheelTarget::list) {
            // Move skips headings and crosses chapter boundaries one row at a time. Apply
            // every complete notch, then ask native focus only once for the final entry.
            ml::Cursor c=ui.cur;
            const int dir=notches>0 ? -1 : 1;
            for(int n=0;n<rows.n && notches!=0;++n,notches+=dir) {
                const ml::Cursor next=ml::Move(rows.items,rows.n,ui.filter,ui.search,c,dir,lines,kLineMost);
                if(next.entry==c.entry && next.chapter==c.chapter)break;
                c=next;
            }
            SetCursor(self,c,"the wheel");
        }
    }
    // R3 / R (R only while nothing is typed): back to the current mission.
    if(((r3 && !was.r3) || (!searching && rKey && !was.rKey)) && rows.currentEntry>=0) {
        if(host)ChooseEntry(self,rows.currentEntry,"back to the current mission");
        if(rows.currentPlace>=0)MoveTo(CentreOn(Destination(),PlacePoint(rows.currentPlace),s),kFollowSeconds);
    }
    if(havePad) {
        const float rx=Stick(pad.Gamepad.sThumbRX),ry=Stick(pad.Gamepad.sThumbRY);
        if(rx!=0.f || ry!=0.f){const Pixel d=StickPan(rx,ry,dt);Pan(ui.view,s,d.x,d.y);t.used=true;ui.moving=false;}
        // LT out, RT in.
        const bool out=pad.Gamepad.bLeftTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
        const bool in=pad.Gamepad.bRightTrigger>XINPUT_GAMEPAD_TRIGGER_THRESHOLD;
        if(out || in) {
            const float f=HoldZoom(out,in,dt);
            if(f!=1.f)ZoomAt(ui.view,s,kMapFocus,f);
            t.used=true;ui.moving=false;
        }
    }
    t.chose=ui.cur.entry!=chosenBefore || CursorIndex(self)!=stockBefore || ui.focusing>=0;
    // The stock sounds (0x7B2860): the cursor or the difficulty moved here (the stock list is hidden: it plays none).
    if(host && (ui.cur.entry!=chosenBefore || ReadDifficulty(&allBefore)!=difficultyBefore))worldmapui::Sound(worldmapui::Se::move);
    return t;
}

// The stock cursor moved on its own (the host's choice in a room, a focus the stock refused): the list follows it.
void FollowStock(unsigned char* self) noexcept {
    const int cursor=CursorIndex(self);
    if(cursor==ui.lastStock)return;
    ui.lastStock=cursor;
    if(ui.focusing>=0 || cursor==ui.cur.entry || cursor<0)return;
    ml::Cursor c{};
    if(!ml::Show(rows.items,rows.n,ui.filter,ui.search,cursor,c)) {
        ui.filter=ml::Filter::all;ui.search[0]=0;
        ml::Show(rows.items,rows.n,ui.filter,ui.search,cursor,c);
    }
    ui.briefScroll=0;
    ui.cur=c;
    Rebuild();
}
// The cursor's mission at another place: the map goes there (centred between the columns).
void FollowPlace(const Screen& s) noexcept {
    const int place=EntryPlace(ui.cur.entry);
    if(place<0 || place==ui.lastPlace)return;
    ui.lastPlace=place;
    MoveTo(CentreOn(Destination(),PlacePoint(place),s),kFollowSeconds);
}

// The shot's markers, top bar, list and right column from the rows and the cursor.
void Describe(Shot& out,unsigned char* self,const Screen& s) noexcept {
    out.lang=hudtext::InUse();
    out.confirmable=Confirmable(self);
    out.online=crew::edf41net::Online();
    const int cursor=ui.cur.entry;
    // What is lit: the spot under the pointer (while another is held, none), else the focus.
    ml::Box pressBox{};
    const ml::On spot=SpotAt(self,ui.pointer,&pressBox);
    out.pad=ui.pad;
    out.buttons=ui.focus.spot!=ml::Spot::none;
    out.focusBox=ui.focusBox;
    out.hover=!ui.pad && !out.buttons && !ui.mouse.dragging && spot.spot!=ml::Spot::none &&
        (!ui.mouse.held || ml::Same(spot,ui.mouse.pressed));
    out.held=out.hover && ui.mouse.held;
    out.pressBox=pressBox;
    out.chapterPrev=CanStepChapter(-1) && out.confirmable;
    out.chapterNext=CanStepChapter(1) && out.confirmable;
    out.canLaunch=CanLaunch(self);
    // The markers at the shot's view (worldmap_logic.h Gather): a gathered group one (its count; named after its lead's
    // place), a spread group's missions and a lone one each its own (its title); the routes' ends on them.
    Lay(out.view,s);
    LayStack();
    out.theme=cursor>=0 && cursor<rows.n ? worldmapui::MissionTheme(rows.row[cursor]) : uiskin::Theme{};
    auto groupOf=[](int e) { return e>=0 && e<rows.n ? lay.marks[e].group : -1; };
    auto markOf=[&](int e,int place) { return groupOf(e)>=0 ? lay.marks[e].at : ToScreen(out.view,s,PlacePoint(place)); };
    const int chosenGroup=groupOf(cursor),currentGroup=groupOf(rows.currentEntry);
    out.current=rows.currentPlace;
    if(out.current>=0)out.fromAt=markOf(rows.currentEntry,out.current);
    out.targetCount=rows.targetCount;
    for(int i=0;i<rows.targetCount;++i) {
        out.targets[i]=rows.targets[i];out.targetState[i]=rows.targetState[i];
        out.targetAt[i]=markOf(rows.targetEntry[i],rows.targets[i]);
    }
    const bool filtering=ui.filter!=ml::Filter::all || ui.search[0]!=0;
    auto groupMatched=[&](int g) noexcept {
        if(!filtering)return true;
        for(int i=0;i<rows.n;++i)
            if(lay.marks[i].group==g && ml::Matches(rows.items[i],ui.filter,ui.search))return true;
        return false;
    };
    int hoverEntry=-1, hoverGroup=-1;
    if(out.hover && spot.spot==ml::Spot::marker)hoverEntry=spot.index;
    if(out.hover && (spot.spot==ml::Spot::marker || spot.spot==ml::Spot::gathered))hoverGroup=groupOf(spot.index);
    auto add=[&](Pixel at,int lead,int count,bool spread,bool chosen,bool current,bool matched,bool hovered) {
        if(out.markCount>=kShotMarks || !ml::InBox(ml::kMapArea,at.x,at.y))return;
        ShotMark& m=out.marks[out.markCount++];
        m.at=at;m.state=rows.state[lead];m.count=count;m.spread=spread;m.chosen=chosen;m.current=current;m.matched=matched;m.hovered=hovered;
        // An open stack already names its place. Its label would sit on the connector.
        if(!(count>1 && stackNow.on && lay.marks[lead].group==stackNow.group))
            wcsncpy_s(m.label,count>1 ? PlaceName(rows.place[lead]) : rows.title[lead],_TRUNCATE);
    };
    auto rankOf=[](bool hovered,bool chosen,bool current,int state) {
        return hovered ? 0 : chosen ? 1 : current ? 2 : state==1 || state==2 ? 3 : state==0 ? 4 : 5;
    };
    for(int rank=0;rank<6;++rank) {
        for(int g=0;g<lay.count;++g) {
            const Group& gr=lay.groups[g];
            if(gr.spread)continue;
            const bool chosen=g==chosenGroup,current=g==currentGroup,hovered=g==hoverGroup;
            if(rankOf(hovered,chosen,current,gr.state)==rank)add(gr.at,gr.lead,gr.count,false,chosen,current,groupMatched(g),hovered);
        }
        for(int i=0;i<rows.n;++i) {
            const int g=lay.marks[i].group;
            if(g<0 || !lay.groups[g].spread)continue;
            const bool chosen=i==cursor,current=i==rows.currentEntry,hovered=i==hoverEntry;
            const bool matched=!filtering || ml::Matches(rows.items[i],ui.filter,ui.search);
            if(rankOf(hovered,chosen,current,rows.state[i])==rank)add(lay.marks[i].at,i,1,true,chosen,current,matched,hovered);
        }
    }
    // The stacked list.
    {
        const int cg=groupOf(cursor);
        out.stackKey=out.confirmable && (ui.stackOpen || (cg>=0 && !lay.groups[cg].spread && lay.groups[cg].count>1));
        const StackNow& k=stackNow;
        if(k.on && k.group>=0 && k.group<lay.count) {
            const Group& gr=lay.groups[k.group];
            out.stackOn=true;out.stackBox=k.box;out.stackAt=gr.at;out.stackTotal=k.count;out.stackFirst=k.first;
            out.stackCursor=k.cursor;
            _snwprintf_s(out.stackHead,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapStackHead),PlaceName(rows.place[gr.lead]),k.count);
            for(int i=0;i<kStackRows && k.first+i<k.count;++i) {
                const int e=k.rows[k.first+i];
                Shot::StackRow& r=out.stack[out.stackRows++];
                r.state=rows.state[e];r.current=e==rows.currentEntry;
                wcsncpy_s(r.title,rows.title[e],_TRUNCATE);
                if(rows.place[e]!=rows.place[gr.lead])wcsncpy_s(r.place,PlaceName(rows.place[e]),_TRUNCATE);
            }
        }
    }
    // The 任务包 chip and its menu.
    const int pack=CurrentPack();
    out.packShown=out.confirmable && ui.packCount>0;
    if(out.packShown) {
        wcsncpy_s(out.packName,pack>=0 ? ui.packs[pack].name : L"-",_TRUNCATE);
        out.menuOpen=ui.menuOpen;
        out.menuTotal=ui.packCount;
        out.menuCursor=ui.menuCursor;
        out.menuFirst=ml::PackFirst(ui.menuCursor,ui.packCount);
        for(int i=0;i<ml::kPackRows && out.menuFirst+i<ui.packCount;++i) {
            wcsncpy_s(out.menuName[i],ui.packs[out.menuFirst+i].name,_TRUNCATE);
            out.menuCurrent[i]=ui.packs[out.menuFirst+i].current;
            ++out.menuCount;
        }
    }
    // The top bar and the list.
    out.filter=ui.filter;
    out.openHasAny=ml::FilterHasAny(rows.items,rows.n,ml::Filter::open);
    out.searchFocused=ui.searchFocused;
    out.medalAllClasses=ui.medalAllClasses;
    out.classCount=MedalClassCount();
    out.curClass=wequip::CurrentClass(0);
    if(out.curClass<0 || out.curClass>=out.classCount)out.curClass=0;
    out.completionBp=ComputeCompletionBp(RowCount(),out.classCount);
    wcsncpy_s(out.search,ui.search,_TRUNCATE);
    if(ui.search[0]) {
        int matches=0;
        for(int i=0;i<lineCount;++i)if(!lines[i].heading)++matches;
        _snwprintf_s(out.listHead,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapSearchHead),ui.search,matches);
    } else {
        // (the list is the current pack's: its name, as the 任务包 menu names it; none to read: the screen's title)
        _snwprintf_s(out.listHead,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapChapterHead),
                     pack>=0 ? ui.packs[pack].name : hudtext::Tr(hudtext::Tx::mapSelTitle),ui.cur.chapter+1,
                     ml::ChapterCount(rows.n));
    }
    out.listEmpty=lineCount==0;
    out.moreAbove=ui.listFirst>0;
    float y=ml::kListTop;
    for(int i=ui.listFirst;i<lineCount && out.lineCount<kShownLines;++i) {
        const float h=ml::LineHeight(lines[i]);
        if(y+h>ml::kListBottom+0.5f){out.moreBelow=true;break;}
        ShotLine& l=out.line[out.lineCount++];
        l.heading=lines[i].heading;
        l.section=lines[i].section;
        if(!l.heading) {
            const int e=lines[i].entry;
            l.state=rows.state[e];
            l.missionNum=rows.row[e]+1;
            l.medals=RowMedalMask(rows.row[e],ui.medalAllClasses,out.curClass,out.classCount);
            l.cursor=e==cursor;
            wcsncpy_s(l.title,rows.title[e],_TRUNCATE);
            wcsncpy_s(l.place,PlaceName(rows.place[e]),_TRUNCATE);
        }
        y+=h;
    }
    if(out.lineCount<lineCount-ui.listFirst)out.moreBelow=true;
    // The right column.
    out.any=cursor>=0 && cursor<rows.n;
    if(out.any) {
        out.state=rows.state[cursor];
        out.sideMissionNum=rows.row[cursor]+1;
        out.sideMedals=RowMedalMask(rows.row[cursor],ui.medalAllClasses,out.curClass,out.classCount,out.sideClassCleared);
        wcsncpy_s(out.sideLabel,PlaceName(rows.place[cursor]),_TRUNCATE);
        wcsncpy_s(out.sideTitle,rows.title[cursor],_TRUNCATE);
        if(rows.state[cursor]==3)wcsncpy_s(out.briefing,hudtext::Tr(hudtext::Tx::mapLockedHint),_TRUNCATE);
        else Briefing(rows.row[cursor],out.briefing,std::size(out.briefing));
        // Wrap once on the UI thread. Even a briefing with a line break after every
        // character fits; publish just the visible slices, with no scroll debt at either end.
        int start[kBriefingMost],length[kBriefingMost];
        bool more=false;
        const int total=ml::Wrap(out.briefing,ml::kSideX1-ml::kSideX0,kBriefSize,start,length,kBriefingMost,&more);
        const int visible=BriefRows(out.confirmable);
        const int maxScroll=total>visible ? total-visible : 0;
        ui.briefScroll=std::clamp(ui.briefScroll,0,maxScroll);
        out.briefAbove=ui.briefScroll>0;
        out.briefBelow=ui.briefScroll<maxScroll;
        for(int i=0;i<visible && ui.briefScroll+i<total;++i) {
            out.briefStart[i]=start[ui.briefScroll+i];
            out.briefLength[i]=length[ui.briefScroll+i];
            ++out.briefRows;
        }
    } else ui.briefScroll=0;
    bool all=false;
    out.difficulty=ReadDifficulty(&all);
    out.difficulties=ml::DifficultyCount(all);
    out.difficultyFree=DifficultyFree(self);
    out.presetCount=ui.ps.count;
    const int remembered=RememberedOf(cursor);
    out.launch=LaunchPreset(remembered,ui.ps.current,ui.ps.count);
    out.remembered=out.launch>=0 && out.launch==remembered;
    for(int i=0;i<ui.ps.count && i<crew::armory::kPresetMost;++i)wcsncpy_s(out.presetName[i],ui.ps.names[i],_TRUNCATE);
    wcsncpy_s(out.note,ui.note,_TRUNCATE);
    out.noteFailed=ui.noteFailed;
}

// A new select object (or the same address after its destructor ran): everything of the last one dropped; the current
// mission read before the stock OnUpdate's first cursor refresh rewrites it.
void Follow(unsigned char* self) noexcept {
    unsigned char* const was=gone.exchange(nullptr);
    if(self==ui.self && was!=self)return;
    ui=Ui{};
    wheel.store(0);
    ui.self=self;
    lineCount=0;
    rows.n=0;
    lay.count=0;
    rows.current=CurrentRow();
    wchar_t why[160]{};
    if(!armorypresets::Load(why,std::size(why)))
        Log("WORLDMAP select %p: the preset book did not read (%ls): 出动方案 shows the loadout in force",static_cast<void*>(self),why);
    armorypresets::Fill(&ui.ps);
}

// A stock button (kBackBit 返回, kConfirmBit) pressed this frame (the merged mask or a pad's: what the layout's update
// 0x84B544 tests).
bool InputPressed(const unsigned char* ctx,unsigned char bit) noexcept {
    __try {
        const unsigned char* const in=*reinterpret_cast<unsigned char* const*>(ctx+kCtxInput);
        if(!in)return false;
        if(in[kInputPressed]&bit)return true;
        for(int slot=0;slot<2;++slot) {
            const int pad=*reinterpret_cast<const int*>(in+kInputPads+4*slot);
            if(pad>=0 && static_cast<std::size_t>(pad)*kPadRecord+kPadPressed<kInputPads && (in[pad*kPadRecord+kPadPressed]&bit))
                return true;
        }
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}
// The stock 返回 pressed in an input copy (CopyStripped's): the merged mask and each pad's record, as 0x84B544 reads
// whichever its layout's pad says.
void PressBack(unsigned char* copy) noexcept {
    copy[kInputPressed]|=kBackBit;
    for(int slot=0;slot<2;++slot) {
        int pad=0;
        std::memcpy(&pad,copy+kInputPads+4*slot,sizeof(pad));
        if(pad<0)continue;
        const std::size_t base=static_cast<std::size_t>(pad)*kPadRecord;
        if(base+kPadRepeat+4>kInputPads)continue;
        copy[base+kPadPressed]|=kBackBit;
    }
}

float ReadDt(const unsigned char* ctx) noexcept {
    float dt=0.f;
    __try { dt=*reinterpret_cast<const float*>(ctx+kCtxDt); } __except(EXCEPTION_EXECUTE_HANDLER){ dt=0.f; }
    return dt>0.f && dt<0.25f ? dt : 1.f/60.f;
}
bool OwnsInput(const unsigned char* ctx) noexcept {
    __try { return *reinterpret_cast<void* const*>(ctx+kCtxInput)!=nullptr; } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

// After the stock OnUpdate: the asked focus checked (+0x778 follows it there; refused: the list back on the stock's),
// a confirm made.
void AfterStock(unsigned char* self) noexcept {
    if(ui.focusing>=0) {
        if(CursorIndex(self)==ui.focusing){ui.focusing=-1;ui.lastStock=CursorIndex(self);}
        else if(++ui.focusFrames>=3) {
            if(!ui.focusLogged)Log("WORLDMAP select %p: the native focus did not reach entry %d (cursor %d)",
                                   static_cast<void*>(self),ui.focusing,CursorIndex(self));
            ui.focusLogged=true;
            ui.focusing=-1;
            ui.lastStock=-2;   // FollowStock puts the list back on the stock cursor
        }
    }
    if(ui.confirm>=0) {
        const int want=ui.confirm;
        ui.confirm=-1;
        const int cursor=CursorIndex(self);
        if(cursor!=want) {
            Log("WORLDMAP select %p: entry %d confirmed but the cursor is on %d: not confirmed",static_cast<void*>(self),want,cursor);
        } else if(!Enterable(rows.state[cursor])) {
            Log("WORLDMAP select %p: entry %d confirmed but it is not open",static_cast<void*>(self),cursor);
        } else {
            Log("WORLDMAP select %p: confirm entry %d (row %d) by a click",static_cast<void*>(self),cursor,rows.row[cursor]);
            worldmapui::Sound(worldmapui::Se::confirm);   // (a click's confirm: the stock's button not pressed, no sound of its own)
            // (the direct call skips the callback's hook)
            if(!launchOk || Launch(self,"a click's confirm"))Confirm(self);
        }
    }
    FollowPending(self);
}

std::uint64_t __fastcall UpdateHook(unsigned char* self,unsigned char* ctx) {
    Follow(self);
    const int gs=gpuState.load();
    if(!Cfg().enabled || !ctx || !OpenTiles() || gs==kGpuBroken) {
        if(ui.hidden){ShowList(self,true);ui.hidden=false;}
        Shot off;
        Publish(off);
        return nextUpdate(self,ctx);
    }
    const Geometry g=ReadGeometry();
    const Screen s=g.Screen();
    const float dt=ReadDt(ctx);
    const bool input=OwnsInput(ctx);
    Taken t;
    if(gs==kGpuReady) {
        // The list goes only once the map has been drawn (a device the draw cannot use keeps the stock list).
        ShowList(self,false,!ui.hidden);
        ui.hidden=true;
        if(!ui.started)Start(self,s);
        FollowStock(self);
        t=TakeInput(self,ctx,g,dt,input);
        if(!ui.panel.active)FollowPlace(s);
        if(ui.moving) {
            ui.moveT+=dt/ui.moveSeconds;
            ui.view=Blend(ui.from,ui.to,ui.moveT,s);
            if(ui.moveT>=1.f)ui.moving=false;
        }
    } else if(!ui.started) {
        ui.view=Whole(0.5f,s);   // the first draw (the device's objects made) shows the whole Earth
    }
    Clamp(ui.view,s);
    if(gs==kGpuReady && updateHook) {
        worldmapui::Frame f;
        f.view=ui.view;f.screen=s;
        f.viewport=g.viewport;
        f.pointer=ui.pointer;f.pointerShown=ui.pointerShown;f.select=self;
        if(updateHook(f,input && !t.used,dt,updateUser))t.used=true;
    }
    static Shot on;   // UI thread only (large: not on the game's stack)
    on=Shot{};
    on.on=true;on.select=self;on.view=ui.view;on.pointer=ui.pointer;on.pointerShown=ui.pointerShown;
    if(ui.started)Describe(on,self,s);
    if(ui.panel.active){
        if(!strategyUi){
            strategyUi.reset(new(std::nothrow) armory::View());
            strategyShot.reset(new(std::nothrow) armory::View());
            strategyDraw.reset(new(std::nothrow) armory::View());
        }
        if(strategyUi && strategyShot && strategyDraw){
            on.strategyOn=true;on.view=ui.view;
            const auto previous=uiskin::Current();
            uiskin::Current()=strategyUi->theme=on.theme;
            strategy::Build(ui.panel,*strategyUi,unsigned(GetTickCount64()/16));
            if(ui.note[0])armory::DrawToast(strategyUi->layer[1],ui.note,ui.noteFailed);
            uiskin::Current()=previous;
        }else {ui.panel.active=false;Log("CAMPAIGN map memory unavailable");}
    }
    Publish(on);
    std::uint64_t result;
    const bool wasUpdatingStock=mapUpdatingStock;
    mapUpdatingStock=true;
    alignas(16) static unsigned char stripped[kInputCopy];   // UI thread only
    if(!ui.started) {
        result=nextUpdate(self,ctx);   // the stock list still shown (the map not drawn yet): its own input
    } else if(ui.leave==1 && input) {
        // Back always leaves the select. Only explicit workspace navigation opens another overlay.
        alignas(8) unsigned char copy[kCtxSize];
        std::memcpy(copy,ctx,kCtxSize);
        if(crew::worldmapui::CopyStripped(ctx,stripped,0xFFFFFFFFu)) {
            PressBack(stripped);
            unsigned char* const in=stripped;
            std::memcpy(copy+kCtxInput,&in,sizeof(in));
            // Plain 返回 too: 整备 is what the HQ and the room show, so the page left comes back over the closing select
            // (it used to leave the stock menu). A pack asked: the HQ is on its way out instead.
            if(ui.leaveTab>=0)crew::armoryui::AskOpen(ui.leaveTab);
            else if(!crew::PackSwitchAsked())
                crew::armoryui::AskOpen(crew::armoryui::LastTab()>=0 ? crew::armoryui::LastTab() : crew::armory::tabs::kPlayer);
            ui.confirm=-1;
            ui.pending=-1;
            ui.leave=2;
            Log("WORLDMAP select %p: stock 返回 pressed (workspace %d)",static_cast<void*>(self),ui.leaveTab);
        } else {
            std::memset(copy+kCtxInput,0,sizeof(void*));
            ui.leave=0;
            Log("WORLDMAP select %p: its input not readable: the stock 返回 not pressed",
                static_cast<void*>(self));
        }
        ui.leaveTab=-1;
        result=nextUpdate(self,copy);
    } else if(t.used || ui.leave) {
        // The stock OnUpdate as when it does not own the input (§5.2): no scroll, no button; its cursor refresh runs.
        alignas(8) unsigned char copy[kCtxSize];
        std::memcpy(copy,ctx,kCtxSize);
        std::memset(copy+kCtxInput,0,sizeof(void*));
        result=nextUpdate(self,copy);
    } else if(input) {
        const unsigned strip=kNavBits|(t.chose ? kConfirmBit : 0u);
        if(crew::worldmapui::CopyStripped(ctx,stripped,strip)) {
            alignas(8) unsigned char copy[kCtxSize];
            std::memcpy(copy,ctx,kCtxSize);
            unsigned char* const in=stripped;
            std::memcpy(copy+kCtxInput,&in,sizeof(in));
            result=nextUpdate(self,copy);
        } else {
            alignas(8) unsigned char copy[kCtxSize];
            std::memcpy(copy,ctx,kCtxSize);
            std::memset(copy+kCtxInput,0,sizeof(void*));
            result=nextUpdate(self,copy);
        }
    } else {
        result=nextUpdate(self,ctx);
    }
    mapUpdatingStock=wasUpdatingStock;
    if(ui.started)AfterStock(self);
    return result;
}

// --- The draw ---
bool ReadDrawCtx(const unsigned char* ctx,ID3D11DeviceContext** device,int* vp) noexcept {
    __try {
        *device=*reinterpret_cast<ID3D11DeviceContext* const*>(ctx+kDrawDevice);
        std::memcpy(vp,ctx+kDrawViewport,4*sizeof(int));
        return *device!=nullptr;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

// The base map's tiles of view v (the coarser ancestor where a tile is not there); their indices, centre first, in xy.
constexpr int kMostVisible=64;
int DrawTiles(const View& v,const Screen& screen,int* xy) noexcept {
    const int level=LevelFor(v,screen);
    const TileSpan span=Visible(v,screen,level);
    const int n=CentreFirst(v,screen,span,xy,kMostVisible);
    auto has=[](int i) { return i>=0 && cache->Has(i); };
    for(int i=0;i<n;++i) {
        const int x=xy[2*i],y=xy[2*i+1];
        int ax=0,ay=0;
        MapRect uv{};
        const int z=Cover(level,WrapColumn(level,x),y,has,&ax,&ay,&uv);
        if(z<0)continue;
        const MapRect r=TileRect(level,x,y);
        const Pixel p0=ToScreenUnwrapped(v,screen,r.u0,r.v0),p1=ToScreenUnwrapped(v,screen,r.u1,r.v1);
        cache->Draw(*renderer,TileIndex(z,ax,ay),p0.x,p0.y,p1.x,p1.y,uv.u0,uv.v0,uv.u1,uv.v1,frame);
    }
    return n;
}

float Seconds() noexcept { return static_cast<float>(GetTickCount64()%1000000ull)/1000.f; }

// A label at (x, y) (its top left), shadowed; at most `maxW` wide (0: any), fitted as text_fit.h's shrink says (smaller,
// then cut with an ellipsis; ui_text.h Labels::Draw); its width as drawn.
float Text(const wchar_t* text,float x,float y,float size,bool bold,std::uint32_t argb,float maxW=0.f) noexcept {
    return labels->Draw(*renderer,text,x,y,size,argb,uitext::Align::left,bold,drawn.lang,frame,maxW,true).w;
}
void Sprite(ID3D11ShaderResourceView* view,Pixel c,float r,std::uint32_t argb) noexcept {
    if(view)renderer->Image(view,c.x-r,c.y-r,c.x+r,c.y+r,0.f,0.f,1.f,1.f,argb);
}
bool Near(Pixel p,const Screen& s,float margin) noexcept {
    return p.x>-margin && p.y>-margin && p.x<s.w+margin && p.y<s.h+margin;
}

// A label at (x, y) aligned as asked, no shadow (the panels' text).
float Flat(const wchar_t* text,float x,float y,float size,bool bold,std::uint32_t argb,uitext::Align align=uitext::Align::left,
           float maxW=0.f) noexcept {
    return labels->Draw(*renderer,text,x,y,size,argb,align,bold,drawn.lang,frame,maxW,false).w;
}
// A box filled, its border `width` thick inside it (0: none).
void Frame(ml::Box b,std::uint32_t fill,std::uint32_t border,float width) noexcept {
    if(width>0.f) {
        renderer->Rect(b.x0,b.y0,b.x1,b.y1,border);
        renderer->Rect(b.x0+width,b.y0+width,b.x1-width,b.y1-width,fill);
    } else {
        renderer->Rect(b.x0,b.y0,b.x1,b.y1,fill);
    }
}
std::uint32_t Dim(std::uint32_t argb) noexcept { return ((argb>>25)<<24)|(argb&0x00FFFFFFu); }   // half its alpha
const wchar_t* DrawnPlaceName(int place) noexcept {
    const int lang=static_cast<int>(drawn.lang);
    return place>=0 && place<kPlaceCount ? kPlaces[place].name[lang>=0 && lang<hudtext::kLangs ? lang : 0] : L"";
}

// The inks (the stock's light text on its dark windows, ui_skin_logic.h) and the map's own marks (the pins' states,
// the routes); the windows, rows and buttons are the stock pieces in the cursor's mission's colour set (Skinned).
constexpr std::uint32_t kInk=uiskin::kInk,kInkSoft=0xFFB5AC93u,kInkBrief=0xFFD8D0B8u,kInkLocked=0xFF968D74u,
    kOrange=0xFFF07A10u,kGreen=0xFF6CC070u,kLockedPin=0xFF5A5440u,kDark=uiskin::kInkDark;
std::uint32_t PinFill(int state) noexcept {
    switch(state) { case 0: return kGreen; case 1: case 2: return kOrange; default: return kLockedPin; }
}
uiskin::Palette Pal() noexcept { return uiskin::PaletteOf(drawn.theme.set); }
// Stock piece `p` in state `st` over `b`, of the shot's colour set (ui_skin_logic.h Slices; nothing when the skin file
// is missing: src/ui_skin.cpp logs it once).
void Skinned(uiskin::Piece p,uiskin::State st,ml::Box b) noexcept {
    ID3D11ShaderResourceView* const t=labels->Skin(*renderer,uiskin::TextureIndex(p,drawn.theme.set));
    if(!t)return;
    uiskin::Slice sl[9];
    const int n=uiskin::Slices(p,drawn.theme.set,st,uiskin::Rect{b.x0,b.y0,b.x1,b.y1},sl);
    for(int i=0;i<n;++i)renderer->Image(t,sl[i].x0,sl[i].y0,sl[i].x1,sl[i].y1,sl[i].u0,sl[i].v0,sl[i].u1,sl[i].v1,0xFFFFFFFFu);
}
void Window(ml::Box b) noexcept {
    const std::uint32_t base=(uiskin::ScreenBase(drawn.theme.bg)&0x00FFFFFFu)|0xE6000000u;
    renderer->Rect(b.x0+4.f,b.y0+4.f,b.x1-4.f,b.y1-4.f,base);
    Skinned(uiskin::Piece::window,uiskin::State::normal,b);
}
bool SameBox(ml::Box a,ml::Box b) noexcept { return std::fabs(a.x0-b.x0)<0.5f && std::fabs(a.y0-b.y0)<0.5f && std::fabs(a.x1-b.x1)<0.5f; }
// Button or row `b` lit (the pointer on it, the pad's focus) / held down. (Describe's hit test: a disabled one is neither.)
bool Lit(ml::Box b) noexcept {
    if(drawn.buttons && !drawn.menuOpen)return SameBox(b,drawn.focusBox);
    return drawn.hover && SameBox(b,drawn.pressBox);
}
bool Held(ml::Box b) noexcept { return drawn.held && SameBox(b,drawn.pressBox); }
void Pill(ml::Box b,uiskin::State st,bool accentBar=false) noexcept {
    const bool hover=Lit(b);
    const uiskin::Palette pal=Pal();
    const std::uint32_t baseRgb=uiskin::ScreenBase(drawn.theme.bg)&0x00FFFFFFu;
    std::uint32_t fill=0, edge=pal.rowEdge;
    switch(st) {
    case uiskin::State::focus:
        fill=uiskin::Picked(drawn.theme.set,drawn.theme.bg);
        edge=uiskin::Bright(drawn.theme.set);
        break;
    case uiskin::State::press:
        fill=uiskin::Picked(drawn.theme.set,drawn.theme.bg);
        edge=pal.panelEdge;
        break;
    case uiskin::State::disable:
        fill=baseRgb|0x94000000u;
        edge=(pal.rowEdge&0x00FFFFFFu)|0x60000000u;
        break;
    default:
        fill=hover ? ((pal.button&0x00FFFFFFu)|0xB0000000u) : (baseRgb|0xD4000000u);
        edge=hover ? pal.panelEdge : pal.rowEdge;
        break;
    }
    Frame(b,fill,hover ? kInk : edge,hover ? 2.f : 1.f);
    if(Held(b))renderer->Rect(b.x0,b.y0,b.x1,b.y1,0x80000000u);
    if(accentBar)renderer->Rect(b.x0+2.f,b.y1-3.f,b.x1-2.f,b.y1,uiskin::Bright(drawn.theme.set));
}
void Button(ml::Box b,uiskin::State st) noexcept { Pill(b,st,st==uiskin::State::focus); }
// A list row: the cell, plus clean highlight bar (no right-end dark notch covering medal pips).
void Row(ml::Box b,bool cursor) noexcept {
    const bool hover=Lit(b);
    Skinned(uiskin::Piece::cell,uiskin::State::normal,b);
    if(cursor) {
        const uiskin::Palette pal=Pal();
        const std::uint32_t fill=(pal.accent&0x00FFFFFFu)|0x78000000u;
        renderer->Rect(b.x0,b.y0,b.x1,b.y1,fill);
        renderer->Rect(b.x0,b.y0,b.x0+4.f,b.y1,uiskin::kCursorBar);
        renderer->Rect(b.x0,b.y0,b.x1,b.y0+1.f,(uiskin::kCursorBar&0x00FFFFFFu)|0x90000000u);
        renderer->Rect(b.x0,b.y1-1.f,b.x1,b.y1,(uiskin::kCursorBar&0x00FFFFFFu)|0x90000000u);
    } else if(hover) {
        renderer->Rect(b.x0,b.y0,b.x1,b.y1,0x28FFFFFFu);
    }
    if(Held(b))renderer->Rect(b.x0,b.y0,b.x1,b.y1,0x60000000u);
}

// The routes: dashed great circles from the current mission's place to its successors' (under the markers, clear of
// them; one shorter than two pin diameters not drawn), bent onto the markers where they are not at their places
// (gathered, spread).
void DrawRoutes(const View& v,const Screen& s) noexcept {
    const Shot& d=drawn;
    if(d.current<0)return;
    const float now=Seconds();
    const float clear=kPinRadius+6.f;
    const Place& from=kPlaces[d.current];
    const Pixel a0=d.fromAt,pa=ToScreen(v,s,PlacePoint(d.current));
    for(int t=0;t<d.targetCount;++t) {
        const Pixel b0=d.targetAt[t],pb=ToScreen(v,s,PlacePoint(d.targets[t]));
        float cut=0.f;
        if(!RouteClear(a0,b0,clear,&cut))continue;
        const Place& to=kPlaces[d.targets[t]];
        LatLon line[48];
        const int n=GreatCircle(LatLon{from.lat,from.lon},LatLon{to.lat,to.lon},line,48);
        MapPoint m[48];
        for(int i=0;i<n;++i)m[i]=Project(line[i].lat,line[i].lon);
        Unwrap(m,n);
        for(int copy=-1;copy<=1;++copy) {
            Pixel p[48];
            bool any=false;
            for(int i=0;i<n;++i) {
                p[i]=ToScreenUnwrapped(v,s,m[i].u+static_cast<float>(copy),m[i].v);
                if(copy==0 && n>1) {   // (the markers' offsets from their places, shared out along the line)
                    const float f=static_cast<float>(i)/static_cast<float>(n-1);
                    p[i].x+=(a0.x-pa.x)*(1.f-f)+(b0.x-pb.x)*f;
                    p[i].y+=(a0.y-pa.y)*(1.f-f)+(b0.y-pb.y)*f;
                }
                any=any || Near(p[i],s,0.f);
            }
            if(!any)continue;
            // Dashes 16 on, 10 off, marching away from the current mission.
            for(int pass=0;pass<2;++pass) {
                float along=-std::fmod(now*40.f,26.f);
                for(int i=1;i<n;++i) {
                    const float dx=p[i].x-p[i-1].x,dy=p[i].y-p[i-1].y,len=std::sqrt(dx*dx+dy*dy);
                    if(!(len>0.f))continue;
                    float a=0.f;
                    while(a<len) {
                        const float phase=std::fmod(along+a+2600.f,26.f);
                        const float step=phase<16.f ? 16.f-phase : 26.f-phase;
                        const float b=a+step<len ? a+step : len;
                        const float mx=p[i-1].x+dx*(a+b)*0.5f/len,my=p[i-1].y+dy*(a+b)*0.5f/len;
                        const bool nearEnd=copy==0 && ((mx-a0.x)*(mx-a0.x)+(my-a0.y)*(my-a0.y)<clear*clear ||
                                                       (mx-b0.x)*(mx-b0.x)+(my-b0.y)*(my-b0.y)<clear*clear);
                        if(phase<16.f && !nearEnd)
                            renderer->Line(p[i-1].x+dx*a/len,p[i-1].y+dy*a/len,p[i-1].x+dx*b/len,p[i-1].y+dy*b/len,
                                           pass==0 ? 7.f : 3.5f,pass==0 ? 0x90000000u : (d.targetState[t]==3 ? kInkLocked : kOrange));
                        a=b;
                    }
                    along+=len;
                }
            }
        }
    }
}

// The markers (Describe: worldmap_logic.h Gather), in the shot's order (the chosen, the current, the next ones first):
// a gathered group a disc with its count in it, named after its place; a mission its pin (a spread one smaller), named
// after it. The names where they do not run into one already placed (beside, above or below; none left: no name).
constexpr int kNamedMarks=18;
float MarkRadius(const ShotMark& m) noexcept {
    return PinRadiusOf(m.count,m.state,m.spread);
}
void DrawMarkers() noexcept {
    const Shot& d=drawn;
    ID3D11ShaderResourceView* const disc=labels->Disc(*renderer);
    ID3D11ShaderResourceView* const ring=labels->Ring(*renderer);
    const float now=Seconds();
    auto withAlpha=[](std::uint32_t c,bool dim) noexcept -> std::uint32_t {
        return dim ? ((c&0x00FFFFFFu)|0x40000000u) : c;
    };
    // Tactical command markers (highest priority drawn last, on top).
    for(int k=d.markCount-1;k>=0;--k) {
        const ShotMark& m=d.marks[k];
        const bool dim=!m.matched && !m.chosen && !m.hovered;
        const bool next=m.state==1 || m.state==2;
        const float r=MarkRadius(m);
        const std::uint32_t statusCol=PinFill(m.state);
        if(m.current && !dim) {
            const float t=Pulse(now);
            const std::uint32_t a=static_cast<std::uint32_t>((1.f-t)*210.f);
            Sprite(ring,m.at,r+8.f+20.f*t,(a<<24)|0x00FF8C1Au);
        }
        if(m.hovered && !m.chosen)Sprite(ring,m.at,r+6.f,0xD0FFFFFFu);
        if(m.chosen) {
            Sprite(ring,m.at,r+8.f,0xFFFFA828u);
            Sprite(ring,m.at,r+5.f,0xFFFFFFFFu);
        }
        // Subtle dark drop shadow halo for contrast against bright terrain
        Sprite(disc,m.at,r+3.5f,withAlpha(0xB8080C10u,dim));
        // Colored status rim + dark tactical core
        Sprite(disc,m.at,r+1.5f,withAlpha(m.chosen ? 0xFFFFB038u : statusCol,dim));
        if(m.count>1) {
            Sprite(disc,m.at,r-1.5f,withAlpha(0xF00E141Au,dim));
            wchar_t count[12];
            _snwprintf_s(count,_TRUNCATE,L"%d",m.count);
            const float fontSize=m.count>=100 ? 15.f : m.count>=10 ? 17.f : 18.f;
            Flat(count,m.at.x,m.at.y-fontSize*0.56f,fontSize,true,withAlpha(kInk,dim),uitext::Align::centre,2.f*r-4.f);
        } else {
            Sprite(disc,m.at,r-1.5f,withAlpha(0xEB0E141Au,dim));
            Sprite(disc,m.at,next ? 4.8f : 4.0f,withAlpha(statusCol,dim));
        }
    }
    // Tactical dark-backed label pills: never overlap each other AND never cover another marker disc!
    struct Rect4 { float x0,y0,x1,y1; };
    Rect4 placed[kNamedMarks];
    int placedCount=0;
    const uiskin::Palette pal=Pal();
    for(int k=0;k<d.markCount && placedCount<kNamedMarks;++k) {
        const ShotMark& m=d.marks[k];
        if(!m.label[0] || (!m.matched && !m.chosen && !m.hovered))continue;
        const bool hi=m.hovered || m.chosen;
        const float size=hi ? 18.f : 15.f;
        const float r=MarkRadius(m);
        const uitext::Label l=labels->Get(*renderer,m.label,size,hi,d.lang,frame);
        if(!l.view)continue;
        const float padX=8.f, padY=3.f;
        const float tw=l.w>240.f ? 240.f : l.w, th=l.h;
        const float bw=tw+2.f*padX, bh=th+2.f*padY;
        const Pixel at=m.at;
        const Rect4 tries[4]={{at.x+r+9.f,at.y-bh*0.5f,at.x+r+9.f+bw,at.y+bh*0.5f},
                              {at.x-r-9.f-bw,at.y-bh*0.5f,at.x-r-9.f,at.y+bh*0.5f},
                              {at.x-bw*0.5f,at.y-r-9.f-bh,at.x+bw*0.5f,at.y-r-9.f},
                              {at.x-bw*0.5f,at.y+r+9.f,at.x+bw*0.5f,at.y+r+9.f+bh}};
        for(const Rect4& t:tries) {
            if(t.x0<ml::kMapArea.x0+6.f || t.x1>ml::kMapArea.x1-6.f || t.y0<ml::kMapArea.y0+6.f || t.y1>ml::kMapArea.y1-6.f)continue;
            const StackBox& box=d.stackBox;
            bool clash=d.stackOn && t.x0<box.x1 && t.x1>box.x0 && t.y0<box.y1 && t.y1>box.y0;
            for(int q=0;q<placedCount && !clash;++q)
                clash=t.x0<placed[q].x1+4.f && placed[q].x0-4.f<t.x1 && t.y0<placed[q].y1+4.f && placed[q].y0-4.f<t.y1;
            // Also keep labels clear of every other marker disc so dots are never hidden under text!
            for(int j=0;j<d.markCount && !clash;++j) {
                if(j==k)continue;
                const float jr=MarkRadius(d.marks[j])+5.f;
                const float cx=d.marks[j].at.x, cy=d.marks[j].at.y;
                const float nx=cx<t.x0 ? t.x0 : cx>t.x1 ? t.x1 : cx;
                const float ny=cy<t.y0 ? t.y0 : cy>t.y1 ? t.y1 : cy;
                const float dx=cx-nx, dy=cy-ny;
                if(dx*dx+dy*dy<jr*jr)clash=true;
            }
            if(clash)continue;
            placed[placedCount++]=t;
            Frame(ml::Box{t.x0,t.y0,t.x1,t.y1},hi ? 0xE8141A22u : 0xCC0C1016u,hi ? uiskin::kCursorBar : pal.rowEdge,1.f);
            labels->Draw(*renderer,m.label,t.x0+padX,t.y0+padY,size,m.state==3 ? 0xFFB0A890u : kInk,uitext::Align::left,hi,d.lang,frame,
                         240.f,false);
            break;
        }
    }
}

// The routes and the markers (the map's own layer).
void DrawMarks(const View& v,const Screen& s) noexcept {
    DrawRoutes(v,s);
    DrawMarkers();
}

// A mission's state mark at (x, y) (its centre): cleared a tick, open / branch a dot, locked a padlock.
void StateMark(int state,float x,float y,float size) noexcept {
    if(state==0) {
        renderer->Line(x-size*0.45f,y,x-size*0.1f,y+size*0.35f,3.f,kGreen);
        renderer->Line(x-size*0.1f,y+size*0.35f,x+size*0.5f,y-size*0.4f,3.f,kGreen);
    } else if(state==1 || state==2) {
        Sprite(labels->Disc(*renderer),Pixel{x,y},size*0.38f,kOrange);
    } else {
        renderer->Rect(x-size*0.4f,y-size*0.05f,x+size*0.4f,y+size*0.45f,kInkLocked);
        Sprite(labels->Ring(*renderer),Pixel{x,y-size*0.12f},size*0.3f,kInkLocked);
    }
}

// The 任务包 menu under its chip: the packs (the current one marked), the cursor's lit, more above / below marked.
void DrawPackMenu() noexcept {
    const Shot& d=drawn;
    if(!d.packShown || !d.menuOpen || d.menuCount<=0)return;
    const ml::Box b=ml::PackMenuBox(d.menuTotal);
    Window(b);
    for(int i=0;i<d.menuCount;++i) {
        const float y=ml::PackRowTop(b,i);
        const bool cursor=d.menuFirst+i==d.menuCursor;
        Row(ml::PackRowBox(b,i),cursor);
        if(d.menuCurrent[i])Sprite(labels->Disc(*renderer),Pixel{b.x0+ml::kPackMenuPad+14.f,y+ml::kPackRowH*0.5f-1.f},6.f,kGreen);
        Flat(d.menuName[i],b.x0+ml::kPackMenuPad+32.f,y+(ml::kPackRowH-20.f)*0.5f-2.f,20.f,cursor,d.menuCurrent[i] ? kInkSoft : kInk,
             uitext::Align::left,ml::kPackMenuW-2.f*ml::kPackMenuPad-40.f);
    }
    if(d.menuFirst>0)Flat(L"\x25B2",b.x1-24.f,b.y0+2.f,12.f,false,kInkSoft);
    if(d.menuFirst+d.menuCount<d.menuTotal)Flat(L"\x25BC",b.x1-24.f,b.y1-16.f,12.f,false,kInkSoft);
}

// The stacked list (docs/re/worldmap-select-re.md §12.4): a stock window beside its marker joined to it by a line, its head (the
// place, how many), its rows (the cursor's bar, the pointer's lit, the current mission ringed), more above / below.
static_assert(kStackLeft==ml::kWindowEdge.left && kStackRight==ml::kWindowEdge.right);
void DrawStack() noexcept {
    const Shot& d=drawn;
    if(!d.stackOn)return;
    const ml::Box b{d.stackBox.x0,d.stackBox.y0,d.stackBox.x1,d.stackBox.y1};
    const float ex=d.stackAt.x<b.x0 ? b.x0 : d.stackAt.x>b.x1 ? b.x1 : d.stackAt.x;
    const float ey=d.stackAt.y<b.y0 ? b.y0 : d.stackAt.y>b.y1 ? b.y1 : d.stackAt.y;
    // Stop outside the selected ring instead of drawing through the count at the pin centre.
    const float dx=ex-d.stackAt.x,dy=ey-d.stackAt.y,len=std::sqrt(dx*dx+dy*dy);
    const float edge=PinRadiusOf(d.stackTotal,0,false)+10.f;
    if(len>edge) {
        const float sx=d.stackAt.x+dx*edge/len,sy=d.stackAt.y+dy*edge/len;
        renderer->Line(sx,sy,ex,ey,4.f,0xA0000000u);
        renderer->Line(sx,sy,ex,ey,2.f,Pal().panelEdge);
    }
    Window(b);
    const float left=b.x0+ml::kWindowEdge.left,right=b.x1-ml::kWindowEdge.right;
    Flat(d.stackHead,left,b.y0+ml::kWindowEdge.top,19.f,true,kInk,uitext::Align::left,right-left-24.f);
    renderer->Rect(left,b.y0+kStackHead-4.f,right,b.y0+kStackHead-3.f,Pal().rowEdge);
    for(int i=0;i<d.stackRows;++i) {
        const Shot::StackRow& r=d.stack[i];
        const StackBox at=StackRowBox(d.stackBox,i);
        const ml::Box row{at.x0,at.y0,at.x1,at.y1};
        const bool cursor=d.stackFirst+i==d.stackCursor;
        Row(row,cursor);
        StateMark(r.state,row.x0+20.f,(row.y0+row.y1)*0.5f,18.f);
        if(r.current)Sprite(labels->Ring(*renderer),Pixel{row.x0+20.f,(row.y0+row.y1)*0.5f},12.f,kOrange);
        const bool locked=r.state==3;
        const float placeW=r.place[0] ? Flat(r.place,row.x1-8.f,row.y0+13.f,14.f,false,locked ? kInkLocked : kInkSoft,uitext::Align::right,110.f) : 0.f;
        Flat(r.title,row.x0+40.f,row.y0+10.f,18.f,cursor,locked ? kInkLocked : kInk,uitext::Align::left,
             row.x1-row.x0-56.f-placeW);
    }
    if(d.stackFirst>0)Flat(L"\x25B2",b.x1-30.f,b.y0+14.f,12.f,false,kInkSoft);
    if(d.stackFirst+d.stackRows<d.stackTotal)Flat(L"\x25BC",b.x1-30.f,b.y1-kStackPad-2.f,12.f,false,kInkSoft);
}

// The bars (src/ui_chrome.h: the same on every plugin page) drawn with this screen's labels.
uichrome::Canvas ChromeCanvas() noexcept {
    uichrome::Canvas c{*renderer,*labels,drawn.lang,frame};
    c.set=drawn.theme.set;   // (the bars in the cursor's mission's colour set)
    return c;
}

// The top bar: Unified 4-Workspace Tabs (房间, 武器与外观, 支援, 地图), Completion % + Medal Scope (Y), Pack chip, Filters, Search + ×.
void DrawTopBar() noexcept {
    const Shot& d=drawn;
    uichrome::DrawTopBar(ChromeCanvas(),nullptr,nullptr,nullptr,uichrome::TopKind::map);
    const wchar_t* const wsLabels[ml::kShellTabs]={EDF_TR(L"房间"),EDF_TR(L"武器与外观"),EDF_TR(L"支援"),EDF_TR(L"基地"),EDF_TR(L"地图")};
    for(int i=0;i<ml::kShellTabs;++i){
        const ml::Box tb=ml::ShellTab(i);
        const bool active=i==4;
        Pill(tb,active ? uiskin::State::focus : uiskin::State::normal,active);
        Flat(wsLabels[i],(tb.x0+tb.x1)*0.5f,tb.y0+13.f,20.f,active,kInk,uitext::Align::centre,tb.x1-tb.x0-12.f);
    }
    // Clickable Completion % + Class/All-Class Medal Scope badge (mirrors Y key)
    {
        const ml::Box& mb=ml::kMedalToggle;
        Button(mb,d.medalAllClasses ? uiskin::State::focus : uiskin::State::normal);
        wchar_t mtext[96]{};
        _snwprintf_s(mtext,_TRUNCATE,EDF_TR(L"达成率 %d.%02d%% · %ls (Y)"),
                     d.completionBp/100,d.completionBp%100,
                     d.medalAllClasses ? EDF_TR(L"全兵种") : EDF_TR(L"当前兵种"));
        Flat(mtext,(mb.x0+mb.x1)*0.5f,mb.y0+11.f,16.f,true,kInk,uitext::Align::centre,mb.x1-mb.x0-14.f);
    }
    if(d.packShown) {
        const ml::Box& b=ml::kPackChip;
        Button(b,d.menuOpen ? uiskin::State::focus : uiskin::State::normal);
        wchar_t text[kPackName+16];
        _snwprintf_s(text,_TRUNCATE,hudtext::Tr(hudtext::Tx::mapPackChip),d.packName);
        Flat(text,(b.x0+b.x1)*0.5f,b.y0+(b.y1-b.y0-18.f)*0.5f-1.f,17.f,false,kInk,uitext::Align::centre,b.x1-b.x0-14.f);
    }
    static const hudtext::Tx kChip[ml::kFilterCount]={hudtext::Tx::mapFilterAll,hudtext::Tx::mapFilterOpen};
    for(int i=0;i<ml::kFilterCount;++i) {
        const ml::Box b=ml::FilterChip(i);
        const bool enabled=i==0 || d.openHasAny;
        const bool on=static_cast<int>(d.filter)==i;
        Button(b,!enabled ? uiskin::State::disable : on ? uiskin::State::focus : uiskin::State::normal);
        Flat(hudtext::Tr(kChip[i]),(b.x0+b.x1)*0.5f,b.y0+(b.y1-b.y0-18.f)*0.5f-1.f,17.f,on,enabled ? kInk : Dim(kInk),
             uitext::Align::centre,b.x1-b.x0-10.f);
    }
    const ml::Box& sb=ml::kSearchBox;
    Pill(sb,d.searchFocused ? uiskin::State::focus : uiskin::State::normal,d.searchFocused);
    if(d.search[0] || d.searchFocused) {
        wchar_t text[ml::kSearchMost+4];
        _snwprintf_s(text,_TRUNCATE,d.searchFocused ? L"%ls|" : L"%ls",d.search);
        Flat(text,sb.x0+12.f,sb.y0+10.f,18.f,false,kInk,uitext::Align::left,sb.x1-sb.x0-24.f);
        const ml::Box& cb=ml::kSearchClear;
        Button(cb,uiskin::State::normal);
        Flat(L"\x00D7",(cb.x0+cb.x1)*0.5f,cb.y0+8.f,20.f,true,kInk,uitext::Align::centre);
    } else {
        Flat(EDF_TR(L"/ 搜索任务 / 地点..."),sb.x0+12.f,sb.y0+11.f,16.f,false,0xFF9A927Cu,uitext::Align::left,
             sb.x1-sb.x0-24.f);
    }
}

// The left list: its heading (the chapter, or the search), sections (接下来 first!), M001 mission numbers + 5 mini medal pips.
void DrawList() noexcept {
    const Shot& d=drawn;
    const ml::Box& p=ml::kListPanel;
    Window(p);
    const float inner=p.x1-p.x0-40.f;
    Flat(d.listHead,p.x0+24.f,p.y0+20.f,20.f,true,kInk,uitext::Align::left,d.search[0] ? inner-24.f : inner-128.f);
    if(!d.search[0]) {
        const auto arrow=[](ml::Box b,const wchar_t* text,bool can) {
            Button(b,can ? uiskin::State::normal : uiskin::State::disable);
            Flat(text,(b.x0+b.x1)*0.5f,b.y0+11.f,15.f,true,can ? kInk : Dim(kInk),uitext::Align::centre);
        };
        arrow(ml::kChapterPrev,L"\x25C0",d.chapterPrev);
        arrow(ml::kChapterNext,L"\x25B6",d.chapterNext);
    }
    renderer->Rect(p.x0+12.f,ml::kListTop-8.f,p.x1-12.f,ml::kListTop-7.f,Pal().rowEdge);
    // Matches ml::Section order: next, cleared, locked
    static const hudtext::Tx kSection[ml::kSectionCount]={hudtext::Tx::mapSecNext,hudtext::Tx::mapSecCleared,hudtext::Tx::mapSecLocked};
    static constexpr std::uint32_t kMedalCol[5]={0xFF66C870u,0xFF4CA8E8u,0xFFF0B430u,0xFFE86E3Cu,0xFFD060F0u};
    float y=ml::kListTop;
    for(int i=0;i<d.lineCount;++i) {
        const ShotLine& l=d.line[i];
        if(l.heading) {
            Flat(hudtext::Tr(kSection[static_cast<int>(l.section)]),p.x0+22.f,y+10.f,16.f,true,
                 l.section==ml::Section::next ? kOrange : kInkSoft);
            y+=ml::kHeadingH;
            continue;
        }
        const ml::Box r=ml::RowBox(y);
        Row(r,l.cursor);
        StateMark(l.state,r.x0+24.f,(r.y0+r.y1)*0.5f,18.f);
        const bool locked=l.state==3;
        wchar_t numTitle[kTitleMost+16]{};
        _snwprintf_s(numTitle,_TRUNCATE,L"M%03d %ls",l.missionNum,l.title);
        Flat(numTitle,r.x0+46.f,r.y0+7.f,19.f,l.cursor,locked ? kInkLocked : kInk,uitext::Align::left,r.x1-r.x0-136.f);
        Flat(l.place,r.x0+46.f,r.y0+32.f,14.f,false,locked ? kInkLocked : kInkSoft,uitext::Align::left,r.x1-r.x0-136.f);
        // 5 compact difficulty medal pips right-aligned on every row
        if(!locked){
            const float px0=r.x1-82.f, py=(r.y0+r.y1)*0.5f-5.f;
            for(int m=0;m<5;++m){
                const bool cleared=(l.medals&(1u<<m))!=0;
                const float mx=px0+static_cast<float>(m)*14.f;
                renderer->Rect(mx,py,mx+10.f,py+10.f,cleared ? kMedalCol[m] : 0x40A0A0A0u);
            }
        }
        y+=ml::kRowH;
    }
    if(d.listEmpty)Flat(hudtext::Tr(hudtext::Tx::mapNoMatch),(p.x0+p.x1)*0.5f,ml::kListTop+40.f,18.f,false,kInkSoft,
                        uitext::Align::centre,inner);
    if(d.moreAbove)Flat(L"\x25B2",d.search[0] ? p.x1-28.f : ml::kChapterPrev.x0-22.f,ml::kListTop-38.f,14.f,false,kInkSoft);
    if(d.moreBelow)Flat(L"\x25BC",p.x1-28.f,ml::kListBottom+2.f,14.f,false,kInkSoft);
    Flat(hudtext::Tr(hudtext::Tx::mapListHint),p.x0+20.f,p.y1-40.f,15.f,false,kInkSoft,uitext::Align::left,inner);
}

// The right column: M001 + title, scrollable briefing, difficulty + 5-difficulty Medal Wall, explicit 本关专属/跟随当前 + Unbind, 出击.
void DrawSide() noexcept {
    const Shot& d=drawn;
    const ml::Box& p=ml::kSidePanel;
    Window(p);
    const float x=ml::kSideX0,w=ml::kSideX1-ml::kSideX0;
    float y=p.y0+ml::kWindowEdge.top;
    if(!d.confirmable) {
        Flat(hudtext::Tr(hudtext::Tx::mapGuest),x,y,16.f,true,kOrange,uitext::Align::left,w);
        y+=26.f;
    }
    if(d.any) {
        wchar_t labelNum[128]{};
        _snwprintf_s(labelNum,_TRUNCATE,L"M%03d \x00B7 %ls",d.sideMissionNum,d.sideLabel);
        Flat(labelNum,x,y,17.f,false,kInkSoft,uitext::Align::left,w);
        Flat(d.sideTitle,x,y+24.f,24.f,true,d.state==3 ? kInkLocked : kInk,uitext::Align::left,w);
        const float top=BriefTop(d.confirmable);
        for(int i=0;i<d.briefRows;++i) {
            wchar_t line[kBriefingMost];
            const int len=d.briefLength[i];
            std::wmemcpy(line,d.briefing+d.briefStart[i],static_cast<std::size_t>(len));
            line[len]=0;
            Flat(line,x,top+kBriefLine*static_cast<float>(i),kBriefSize,false,kInkBrief,uitext::Align::left,w);
        }
        if(d.briefAbove)Flat(L"\x25B2",ml::kSideX1-4.f,top-16.f,13.f,false,kInkSoft,uitext::Align::right);
        if(d.briefBelow)Flat(L"\x25BC",ml::kSideX1-4.f,kBriefBottom,13.f,false,kInkSoft,uitext::Align::right);
    }
    // Difficulty + 5-Difficulty Medal Wall badges
    Flat(hudtext::Tr(hudtext::Tx::mapDifficulty),x,ml::kDiffTop-30.f,17.f,false,kInkSoft);
    for(int k=0;k<ml::kDifficulties;++k) {
        const ml::Box b=ml::DifficultyBox(k);
        const bool open=k<d.difficulties,on=k==d.difficulty;
        const bool medalOn=(d.sideMedals&(1u<<k))!=0;
        std::uint32_t ink=open ? kInk : kInkLocked;
        if(!d.difficultyFree && !on)ink=Dim(ink);
        Button(b,!open || !d.difficultyFree ? (on ? uiskin::State::press : uiskin::State::disable) :
                 on ? uiskin::State::focus : uiskin::State::normal);
        Flat(ml::DifficultyName(k),(b.x0+b.x1)*0.5f,b.y0+8.f,15.f,on,ink,uitext::Align::centre,b.x1-b.x0-8.f);
        if(d.any && d.state!=3){
            wchar_t badge[24]{};
            if(d.medalAllClasses)_snwprintf_s(badge,_TRUNCATE,L"%ls %d/%d",medalOn ? L"\x2605" : L"\x2606",d.sideClassCleared[k],d.classCount);
            else wcsncpy_s(badge,medalOn ? EDF_TR(L"★ 已通关") : L"\x2014",_TRUNCATE);
            Flat(badge,(b.x0+b.x1)*0.5f,b.y0+27.f,12.f,medalOn,medalOn ? 0xFFF5C842u : kInkSoft,uitext::Align::centre,b.x1-b.x0-6.f);
        }
    }
    if(d.online)Flat(hudtext::Tr(hudtext::Tx::mapDiffRoom),x,ml::DifficultyBox(4).y1+6.f,14.f,false,kInkSoft,uitext::Align::left,w);
    // Presets with explicit [📌 本关专属] vs [跟随当前方案] + clickable [取消绑定]
    {
        wchar_t pHead[64]{};
        _snwprintf_s(pHead,_TRUNCATE,L"%ls \x00B7 %ls",hudtext::Tr(hudtext::Tx::mapPresets),
                     d.remembered ? EDF_TR(L"本关专属") : EDF_TR(L"跟随当前"));
        Flat(pHead,x,ml::kPresetTop-34.f,16.f,d.remembered,d.remembered ? 0xFFF5C842u : kInkSoft,uitext::Align::left,w-92.f);
        if(d.confirmable && d.remembered){
            Button(ml::kUnbindPreset,uiskin::State::normal);
            Flat(EDF_TR(L"取消绑定"),(ml::kUnbindPreset.x0+ml::kUnbindPreset.x1)*0.5f,
                 ml::kUnbindPreset.y0+12.f,13.f,false,kInk,uitext::Align::centre,ml::kUnbindPreset.x1-ml::kUnbindPreset.x0-6.f);
        }
    }
    if(d.presetCount<=0)Flat(hudtext::Tr(hudtext::Tx::mapLaunchNone),x,ml::kPresetTop+4.f,15.f,false,kInkBrief,uitext::Align::left,w);
    for(int i=0;i<d.presetCount && i<crew::armory::kPresetMost;++i) {
        const ml::Box b=ml::PresetBox(i);
        const bool on=i==d.launch;
        Button(b,!d.confirmable ? uiskin::State::disable : on ? uiskin::State::focus : uiskin::State::normal);
        wchar_t name[32];
        _snwprintf_s(name,_TRUNCATE,L"%d %ls",i+1,d.presetName[i]);
        Flat(name,(b.x0+b.x1)*0.5f,b.y0+12.f,15.f,on,d.confirmable ? kInk : Dim(kInk),uitext::Align::centre,b.x1-b.x0-8.f);
    }
    // A start held for the generator / refused: its line over 出击.
    if(d.note[0]) {
        int start[3],length[3];
        bool more=false;
        const int n=ml::Wrap(d.note,w,14.f,start,length,3,&more);
        for(int i=0;i<n;++i) {
            wchar_t line[160];
            const int len=length[i]<158 ? length[i] : 158;
            std::wmemcpy(line,d.note+start[i],static_cast<std::size_t>(len));
            line[len]=0;
            Flat(line,x,ml::kLaunchButton.y0-66.f+20.f*static_cast<float>(i),14.f,false,d.noteFailed ? 0xFFE86060u : kInkBrief,
                 uitext::Align::left,w);
        }
    }
    const ml::Box& go=ml::kLaunchButton;
    const bool can=d.canLaunch;
    Button(go,can ? uiskin::State::normal : uiskin::State::disable);
    if(can){   // the page's one primary action: bright, dark words (src/armory_ui.h Kind::primary)
        renderer->Rect(go.x0,go.y0,go.x1,go.y1,uiskin::Bright(drawn.theme.set));
        if(Lit(go))Frame(go,0,kInk,3.f);
        if(Held(go))renderer->Rect(go.x0,go.y0,go.x1,go.y1,0x30FFFFFFu);
    }
    Flat(hudtext::Tr(hudtext::Tx::mapGo),(go.x0+go.x1)*0.5f,go.y0+17.f,26.f,true,can ? 0xFF0A0806u : Dim(kInk),
         uitext::Align::centre,go.x1-go.x0-16.f);
}

// The key bar: the keys usable now. The room guest (not confirmable: the host's pick, read only) only looks: no
// pick, 出击, difficulty or chapter. Y (the medal, the stock select's own key: passed through) on both.
void DrawKeyBar() noexcept {
    using hudtext::Tr;
    using hudtext::Tx;
    using uichrome::Caps;
    uichrome::Key keys[uichrome::kMostKeys];
    int n=0;
    const Shot& d=drawn;
    const auto key=[&](const wchar_t* label,const wchar_t* pad0,const wchar_t* pad1,const wchar_t* key0,const wchar_t* key1,bool right=false) {
        if(n>=uichrome::kMostKeys)return;
        keys[n++]=d.pad ? Caps(label,pad0,pad1,nullptr,nullptr,right) : Caps(label,nullptr,nullptr,key0,key1,right);
    };
    if(d.menuOpen || d.buttons) {
        key(Tr(Tx::armoryLookHintPick),L"\x271A",nullptr,d.buttons && !d.menuOpen ? L"\x2190\x2192" : L"\x2191\x2193",
            d.buttons && !d.menuOpen ? L"\x2191\x2193" : nullptr);
        key(Tr(Tx::mapKeyConfirm),L"A",nullptr,L"Enter",nullptr);
        key(Tr(Tx::mapKeyLayerBack),L"B",nullptr,L"Esc",nullptr,true);
    } else {
        if(d.confirmable) {
            key(Tr(Tx::mapKeyPick),L"\x2191\x2193",nullptr,L"\x2191\x2193",nullptr);
            if(d.searchFocused && !d.pad)key(Tr(Tx::mapKeyConfirm),nullptr,nullptr,L"Enter",nullptr);
            else if(d.canLaunch)key(Tr(Tx::mapKeyGo),L"A",nullptr,L"Enter",nullptr);
            if(d.difficultyFree)key(Tr(Tx::mapKeyDiff),L"\x2190\x2192",nullptr,L"\x2190\x2192",nullptr);
        }
        if(d.pad || !d.searchFocused) {
            key(Tr(Tx::mapKeyButtons),L"X",nullptr,L"F",nullptr);
            key(EDF_TR(L"切换工作台"),L"LB",L"RB",L"Q",L"E");
            if(d.stackKey)key(Tr(Tx::mapKeyStack),L"L3",nullptr,L"Space",nullptr);
            else if(d.packShown)key(Tr(Tx::mapKeyPack),L"BACK",nullptr,L"Tab",nullptr);
            key(Tr(Tx::mapKeyMedal),L"Y",nullptr,L"Y",nullptr);
        }
        const bool layer=d.stackOn || d.searchFocused || d.search[0];
        key(Tr(layer ? Tx::mapKeyLayerBack : d.online ? Tx::armoryHintLobbyBack : Tx::mapKeyBack),L"B",nullptr,L"Esc",nullptr,true);
    }
    uichrome::DrawBottomBar(ChromeCanvas(),keys,n);
}

// Pass 1 (before the stock draw): the map, the routes, the pins, a stage-2 hook; the tiles fetched.
void DrawMap(unsigned char* self,unsigned char* ctx) noexcept {
    ID3D11DeviceContext* device=nullptr;
    int vp[4]{};
    if(!ReadDrawCtx(ctx,&device,vp))return;
    std::lock_guard<std::mutex> hold(gpuLock);
    if(!renderer)renderer=new(std::nothrow) gpu::Renderer();
    if(!labels)labels=new(std::nothrow) uitext::Labels();
    if(!cache)cache=new(std::nothrow) TileCache();
    if(!renderer || !labels || !cache)return;
    const gpu::Viewport viewport{static_cast<float>(vp[0]),static_cast<float>(vp[1]),static_cast<float>(vp[2]),
                                 static_cast<float>(vp[3])};
    const auto begun=worldmapui::BeginPage(*renderer,device,viewport,uiskin::ScreenBase(drawn.theme.bg));
    if(begun==gpu::Renderer::Begun::broken) {
        if(gpuState.exchange(kGpuBroken)!=kGpuBroken)
            Log("WORLDMAP the map cannot be drawn on this device: %s: the mission select stays stock",renderer->Why());
        renderer->Reset();
        labels->Reset();
        cache->Reset();
        return;
    }
    if(begun!=gpu::Renderer::Begun::ok)return;
    cache->Bind(*renderer);
    struct Ender { gpu::Renderer* r; ~Ender() { r->End(); } } ender{renderer};
    ++frame;
    const Geometry g{viewport,static_cast<float>(renderer->TargetWidth()),static_cast<float>(renderer->TargetHeight())};
    const Screen screen=g.Screen();
    View v=drawn.view;
    Clamp(v,screen);
    int xy[2*kMostVisible];
    const int n=DrawTiles(v,screen,xy);
    if(drawHook && !drawn.strategyOn) {
        worldmapui::Frame f;
        f.view=v;f.screen=screen;f.viewport=viewport;f.pointer=drawn.pointer;f.pointerShown=drawn.pointerShown;f.select=self;
        drawHook(*renderer,f,drawUser);
    }
    // What arrived since the last frame into textures (drawn from the next frame); then what is missing, wanted:
    // levels 0 and 1 (resident: under everything) first, then this view's tiles from the centre out.
    TilePixels tile;
    for(int k=0;k<3 && store->Take(tile);++k) {
        if(tile.index<0 || tile.index>=kTileCount)continue;
        if(tile.w<=0) {
            if(!failed[tile.index])Log("WORLDMAP tile %d (level %d) did not decode: left out",tile.index,LevelOfIndex(tile.index));
            failed[tile.index]=true;
            continue;
        }
        cache->Upload(tile,LevelOfIndex(tile.index),frame);
    }
    const int level=LevelFor(v,screen);
    int want[3+kMostVisible];
    int wanted=0;
    for(int i=0;i<3;++i)if(!cache->Has(i) && !failed[i])want[wanted++]=i;
    for(int i=0;i<n;++i) {
        const int index=TileIndex(level,WrapColumn(level,xy[2*i]),xy[2*i+1]);
        if(index>=0 && !failed[index] && !cache->Has(index))want[wanted++]=index;
    }
    store->Want(want,wanted);
    // The viewport and the target's size for the UI thread (the pointer, the sharpness).
    AcquireSRWLockExclusive(&shotLock);
    geometry=g;
    ReleaseSRWLockExclusive(&shotLock);
    if(!geometryLogged) {
        geometryLogged=true;
        Log("WORLDMAP drawing: viewport (%d, %d) %d x %d, target %d x %d",vp[0],vp[1],vp[2],vp[3],renderer->TargetWidth(),
            renderer->TargetHeight());
    }
    gpuState.store(kGpuReady);
}

// Pass 2 (after the stock draw, under every later screen: a dialog, the main frame): the whole new screen over all the
// select drew (none of its windows kept: worldmap_logic.h SelectCover), the map, the top bar, the list, the right
// column, the key bar, the 任务包 menu, the pointer over everything of the select. True when drawn.
bool DrawOver(unsigned char* ctx) noexcept {
    ID3D11DeviceContext* device=nullptr;
    int vp[4]{};
    if(!ReadDrawCtx(ctx,&device,vp))return false;
    std::lock_guard<std::mutex> hold(gpuLock);
    if(!renderer || !labels || !cache || gpuState.load()!=kGpuReady)return false;
    const gpu::Viewport viewport{static_cast<float>(vp[0]),static_cast<float>(vp[1]),static_cast<float>(vp[2]),
                                 static_cast<float>(vp[3])};
    if(worldmapui::BeginPage(*renderer,device,viewport,uiskin::ScreenBase(drawn.theme.bg))!=gpu::Renderer::Begun::ok)
        return false;
    struct Ender { gpu::Renderer* r; ~Ender() { r->End(); } } ender{renderer};
    cache->Bind(*renderer);
    const Screen screen=Geometry{viewport}.Screen();
    View v=drawn.view;
    Clamp(v,screen);
    int xy[2*kMostVisible];
    DrawTiles(v,screen,xy);
    if(drawn.strategyOn && drawHook){
        renderer->Unclip();
        worldmapui::Frame f;
        f.view=v;f.screen=screen;f.viewport=viewport;f.select=drawn.select;
        drawHook(*renderer,f,drawUser);
        return true;
    }
    DrawMarks(v,screen);
    renderer->Unclip();   // the top and bottom bars may extend across the margins
    DrawStack();
    DrawTopBar();
    DrawList();
    DrawSide();
    DrawKeyBar();
    DrawPackMenu();
    // Subtle tactical crosshair only when hovering over the map canvas itself (not over panels/buttons).
    if(drawn.hover && !drawn.menuOpen && ml::InBox(ml::kMapArea,drawn.pointer.x,drawn.pointer.y)) {
        const float x=drawn.pointer.x,y=drawn.pointer.y;
        renderer->Line(x-9.f,y,x-3.f,y,2.f,0xD0EDE6D2u);
        renderer->Line(x+3.f,y,x+9.f,y,2.f,0xD0EDE6D2u);
        renderer->Line(x,y-9.f,x,y-3.f,2.f,0xD0EDE6D2u);
        renderer->Line(x,y+3.f,x,y+9.f,2.f,0xD0EDE6D2u);
    }
    return true;
}

// The select's own transform (0x7F9E90, what the stock draw places its layout by; the 0.3 s slide in and out,
// docs/re/worldmap-select-re.md §1.2): its translation in *x / *y; false when not readable.
bool Translation(unsigned char* self,float* x,float* y) noexcept {
    alignas(16) float m[16]{};
    __try {
        reinterpret_cast<float*(__fastcall*)(unsigned char*,float*)>(image+kTransform)(self,m);
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
    *x=m[12];*y=m[13];
    return true;
}
// Render thread: the select's motion (worldmap_logic.h MotionStep), the select it is of.
// (A select is told apart by its generation too: the next one may be allocated where the last was.)
// `drawnAt`: the performance counter at its last draw (the seconds MotionStep counts still by; 0 before its first).
struct Slide { unsigned char* self=nullptr; unsigned generation=0; MotionTrack track; Motion logged=Motion::rest; bool any=false;
               long long drawnAt=0; };
Slide slide;
Motion MotionOf(unsigned char* self) noexcept {
    float x=0.f,y=0.f;
    const bool readable=Translation(self,&x,&y);
    const unsigned generation=selectGeneration.load();
    if(slide.self!=self || slide.generation!=generation){slide=Slide{};slide.self=self;slide.generation=generation;}
    LARGE_INTEGER now{},rate{};
    float seconds=0.f;
    if(QueryPerformanceCounter(&now) && QueryPerformanceFrequency(&rate) && rate.QuadPart>0) {
        if(slide.drawnAt)seconds=static_cast<float>(static_cast<double>(now.QuadPart-slide.drawnAt)/static_cast<double>(rate.QuadPart));
        slide.drawnAt=now.QuadPart;
    }
    const Motion m=MotionStep(slide.track,readable,x,y,seconds);
    if(!slide.any || m!=slide.logged) {
        static const char* const kName[]={"entering","at rest","leaving"};
        Log("WORLDMAP select %p: transform translation (%.1f, %.1f)%s: %s",static_cast<void*>(self),static_cast<double>(x),
            static_cast<double>(y),readable ? "" : " (not readable)",kName[static_cast<int>(m)]);
        slide.any=true;slide.logged=m;
    }
    return m;
}

// Who is on screen over the select (worldmap_logic.h SelectCover; docs/re/worldmap-select-re.md §11): the map under the
// stock draw and the whole new screen over all of it, entering, at rest and leaving; 整备 over it while it closes for
// 整备 (armory.h PaintOverSelect).
std::uint64_t __fastcall DrawHook(unsigned char* self,unsigned char* ctx) {
    if(!ctx)return nextDraw(self,ctx);
    Read(drawn);
    const bool mapped=drawn.on && drawn.select==self && gpuState.load()!=kGpuBroken && store;
    const Motion motion=MotionOf(self);   // the transform the stock draw places its layout by (0x7F9E90): a getter
    const SelectCover cover=CoverFor(mapped,motion,armoryui::WaitingOverSelect());
    if(cover==SelectCover::whole)DrawMap(self,ctx);
    const std::uint64_t result=nextDraw(self,ctx);
    armoryui::MapDrawn();   // 整备 held drawn on its screen since it asked for the map: given up once the map is on
    bool drew=false;
    if(cover==SelectCover::whole)drew=DrawOver(ctx);
    else if(cover==SelectCover::armory)drew=armoryui::PaintOverSelect(ctx);
    if(MapInPlace(cover,drew,motion))armoryui::MapShown();
    if(drew)uichrome::CoverStockFrame();   // the map / 整备 painted: the stock frame not over it (ui_chrome.h)
    return result;
}

void* __fastcall GoneHook(unsigned char* self,unsigned flags) {
    {
        AcquireSRWLockExclusive(&shotLock);
        const bool ours=shot.select==self;
        if(ours)shot=Shot{};
        ReleaseSRWLockExclusive(&shotLock);
        if(ours || ui.self==self) {
            gone.store(self);
            wheelToMapUntil.store(0);
            selectGeneration.fetch_add(1);
            if(store)store->Cancel();   // the queued and decoded tiles not taken (up to the whole wanted set)
            std::lock_guard<std::mutex> hold(gpuLock);
            if(renderer)renderer->Reset();   // every texture and device object (made again by the next select)
            if(labels)labels->Reset();
            if(cache)cache->Reset();
            Log("WORLDMAP select %p gone: its textures released",static_cast<void*>(self));
        }
    }
    return nextGone(self,flags);
}

// Direct offline sortie exit (skips redundant HUiSelectDifficulty dialog since difficulty is already selected on [地图]).
// Mirrors EDF.dll 0x8A7C00 exit sequence verbatim; returns true on clean handoff, false to fall through to stock 0x8A8120.
bool LaunchOfflineDirect(unsigned char* screen) noexcept {
    const int cursor=CursorIndex(screen);
    if(cursor<0 || cursor>=rows.n || !Enterable(rows.state[cursor]))return false;
    const int row=rows.row[cursor];
    bool all=false;
    int d=ReadDifficulty(&all);
    if(d<0)d=0;
    const int maxD=all ? 4 : 2;
    if(d>maxD)d=maxD;
    __try {
        unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGameStatus);
        void* const parentCb=*reinterpret_cast<void* const*>(screen+kParentCb);
        if(!gs || !parentCb)return false;
        reinterpret_cast<void(__fastcall*)(unsigned char*,int,bool)>(image+kSetMission)(gs,row,true);
        reinterpret_cast<void(__fastcall*)(unsigned char*,int,bool)>(image+kSetDifficulty)(gs,d,true);
        Shared weak{};
        reinterpret_cast<Shared*(__fastcall*)(unsigned char*,Shared*)>(image+kWeakFromThis)(screen,&weak);
        alignas(16) unsigned char buf[0xA0]{};
        reinterpret_cast<void(__fastcall*)(void*,int,const Shared*,const void*)>(image+kMakeExitNotify)(
            buf,4,&weak,screen+kScreenNameWstr);
        // Release our local weak_ptr ref (0x8A2DD0 already incremented weak.control->weaks for buf's copy).
        if(weak.control && InterlockedDecrement(&weak.control->weaks)==0)
            reinterpret_cast<void(__fastcall*)(ControlBlock*)>(weak.control->vtable[1])(weak.control);
        const WideString kExit=Wide(L"set_exit_code"), kClose=Wide(L"set_close_exit");
        int zero=0;
        reinterpret_cast<void(__fastcall*)(void*,const WideString*,const int*)>(image+kMapInsertInt)(buf+0x18,&kExit,&zero);
        reinterpret_cast<void(__fastcall*)(void*,const WideString*,const int*)>(image+kMapInsertInt)(buf+0x18,&kClose,&zero);
        struct Wrapper { const void* vt; void* data; } wrapper{image+kNotifyWrapVtable,buf};
        void** const cbVt=*reinterpret_cast<void***>(parentCb);
        reinterpret_cast<void(__fastcall*)(void*,Wrapper*)>(cbVt[1])(parentCb,&wrapper);
        reinterpret_cast<void(__fastcall*)(unsigned char*)>(image+kStartClose)(screen);
        reinterpret_cast<void(__fastcall*)(void*)>(image+kFreeNotify)(buf);
        Log("WORLDMAP offline sortie direct launch: row %d diff %d (skipped redundant difficulty dialog)",row,d);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        Log("WORLDMAP offline direct launch faulted: falling back to stock difficulty dialog");
        return false;
    }
}

// The select's confirm callback (Agent_Object<HUiHQMissionSelect>::Invoke, run by its button inside the stock OnUpdate,
// the HQ's and the room's alike): 本关出动's preset switched in before the stock confirm starts the mission, and on
// offline HQ cbHQRequestMission (0x8A8120) skips the redundant native difficulty dialog.
using InvokeFn=std::uint64_t(__fastcall*)(unsigned char*,void*);
InvokeFn nextInvoke=nullptr;
std::uint64_t __fastcall InvokeHook(unsigned char* functor,void* result) {
    unsigned char* screen=nullptr;
    std::uintptr_t pmf=0;
    __try {
        screen=*reinterpret_cast<unsigned char* const*>(functor+kFunctorScreen);
        pmf=*reinterpret_cast<const std::uintptr_t*>(functor+kFunctorPmf);
    } __except(EXCEPTION_EXECUTE_HANDLER){ screen=nullptr; }
    // Held (Launch false): the stock confirm not called, as Invoke itself skips it when the screen is gone (0x8A40E4:
    // its return value is cbRequestMission's void, nobody reads it); AfterStock starts it when the generator is done.
    if(screen && screen==ui.self && pmf==reinterpret_cast<std::uintptr_t>(image+kConfirm) && gone.load()!=screen &&
       !Launch(screen,"the stock confirm"))return 0;
    // Offline HQ only: cbHQRequestMission (0x8A8120) -> launch directly with the selected difficulty, skipping popup!
    if(skipDiffOk && screen && screen==ui.self && pmf==reinterpret_cast<std::uintptr_t>(image+kHqReqMission) &&
       gone.load()!=screen && LaunchOfflineDirect(screen))return 0;
    return nextInvoke(functor,result);
}

// `next` is set before the slot points at the hook.
template<class Fn> bool Chain(unsigned slotRva,unsigned stock,void* hook,Fn& next,const char* what) noexcept {
    void** const slot=reinterpret_cast<void**>(image+slotRva);
    void* const current=Readable(slot,8) ? *slot : nullptr;
    if(!current){Log("HOOK worldmap REFUSED: the select's %s slot is not readable / empty",what);return false;}
    if(current!=image+stock)Log("HOOK worldmap: the select's %s chains onto %p (another plugin)",what,current);
    next=reinterpret_cast<Fn>(current);
    if(PatchVtableSlot(slot,current,hook))return true;
    Log("HOOK worldmap REFUSED: the select's %s slot could not be patched",what);
    return false;
}
// Row's column 7 (0xE0950; 0 when the row is out of range or the code is not as read).
int Column7(int row) noexcept {
    if(!themeOk || row<0)return 0;
    __try {
        unsigned char* const gs=*reinterpret_cast<unsigned char**>(image+kGameStatus);
        return gs ? reinterpret_cast<int(__fastcall*)(unsigned char*,int)>(image+kTheme)(gs+kModeCfg,row) : 0;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return 0; }
}
}  // namespace

namespace worldmapui {
uiskin::Theme MissionTheme(int row) noexcept { return uiskin::ThemeOf(Column7(row)); }
const wchar_t* CurrentKey() noexcept {return RowKey(CurrentRow());}
int CurrentMission() noexcept { return CurrentRow(); }
bool InUnitLab() noexcept {
    const wchar_t* key=RowKey(CurrentRow());
    return key && !_wcsicmp(key,L"EDF6/EDF6TR_UNIT_LAB");
}
void ShowMissionLook(int row) noexcept {
    if(!lookOk || row<0 || row>=RowCount())return;
    __try {
        reinterpret_cast<void(__fastcall*)(int)>(image+kMissionLook)(row);
        reinterpret_cast<void(__fastcall*)(int,bool)>(image+kMissionBgm)(row,true);
    } __except(EXCEPTION_EXECUTE_HANDLER){ Log("WORLDMAP the mission's background / BGM request faulted"); }
}
void Sound(Se se) noexcept {
    if(!soundOk)return;
    // カーソル移動 / 決定 / キャンセル: the stock UI sounds' names (the SE table's keys)
    static const wchar_t* const kNames[]={L"\u30ab\u30fc\u30bd\u30eb\u79fb\u52d5",L"\u6c7a\u5b9a",
                                          L"\u30ad\u30e3\u30f3\u30bb\u30eb"};
    const int i=static_cast<int>(se);
    if(i<0 || i>=static_cast<int>(std::size(kNames)))return;
    __try {
        void* const se_manager=*reinterpret_cast<void**>(image+kSeManager);
        if(se_manager)reinterpret_cast<void(__fastcall*)(void*,const wchar_t*,void*)>(image+kSound)(se_manager,kNames[i],nullptr);
    } __except(EXCEPTION_EXECUTE_HANDLER){}
}
void SetDrawHook(DrawHook hook,void* user) noexcept { drawUser=user;drawHook=hook; }
void SetUpdateHook(UpdateHook hook,void* user) noexcept { updateUser=user;updateHook=hook; }
bool NextMission(wchar_t* title,std::size_t titleCap,wchar_t* place,std::size_t placeCap,int* difficulty) noexcept {
    title[0]=0;place[0]=0;*difficulty=-1;
    const int row=CurrentRow();
    if(row<0 || row>=RowCount())return false;
    Title(row,title,titleCap);
    if(!title[0])return false;
    const wchar_t* const key=RowKey(row);
    wcsncpy_s(place,placeCap,PlaceName(key ? PlaceOfKey(key) : -1),_TRUNCATE);
    bool all=false;
    *difficulty=ReadDifficulty(&all);
    return true;
}
bool CopyStripped(const unsigned char* ctx,unsigned char* out,unsigned strip) noexcept {
    __try {
        const unsigned char* const in=*reinterpret_cast<unsigned char* const*>(ctx+kCtxInput);
        if(!in)return false;
        std::memcpy(out,in,kInputCopy);
        auto clear=[&](std::size_t at) { *reinterpret_cast<unsigned*>(out+at)&=~strip; };
        clear(kInputHeld);clear(kInputPressed);clear(kRepeat);
        for(int slot=0;slot<2;++slot) {
            const int pad=*reinterpret_cast<const int*>(out+kInputPads+4*slot);
            if(pad<0)continue;
            const std::size_t base=static_cast<std::size_t>(pad)*kPadRecord;
            if(base+kPadRepeat+4>kInputPads)continue;
            clear(base+kPadHeld);clear(base+kPadPressed);clear(base+kPadRepeat);
        }
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER){ return false; }
}

}  // namespace worldmapui

bool StrategyInput(const worldmapui::Frame& f,bool input,float,void*) noexcept {
    auto& d=ui.panel;
    if(!d.active || !input || ui.leave)return false;
    d.snap=campaign::Read();
    float px=0,py=0;
    const int probe=campaign::Probe(true,px,py);
    if(probe>=3){
        ui.input.shown=true;ui.input.pointer={px,py};ui.input.press=ui.input.held=probe==3;
    }
    const int id=strategy::Act(d,ui.input,ui.view,f.screen);
    if(probe==4){
        Log("CAMPAIGN map mission=%d focus=%d action=%d",d.mission,d.focus.id,id);
        if(id==32)campaign::ProbeResult();
    }
    if(id==33){d.active=false;ui.lastPlace=-1;}
    if(id==31 || (id>=40 && id<44)){
        constexpr int tab[]={armory::tabs::kRoom,armory::tabs::kPlayer,armory::tabs::kVehicle,armory::tabs::kBase};
        ui.leaveTab=id==31?armory::tabs::kBase:tab[id-40];ui.leave=1;
    }
    if(id==30 && Confirmable(f.select)){
        for(int i=0;i<rows.n;++i){
            const auto* key=RowKey(rows.row[i]);
            if(!key || std::wcscmp(key,campaign::Keys[d.mission]))continue;
            if(!Enterable(rows.state[i])){d.note=L"任务未开放或资源缺失";return true;}
            ChooseEntry(f.select,i,"campaign sortie");
            ui.confirm=i;
            return true;
        }
        for(int i=0;i<ui.packCount;++i)if(ui.packs[i].content==packs::kRange && !ui.packs[i].current){
            PickPack(f.select,i,"campaign theater");return true;
        }
        d.note=L"当前任务包缺少该地点，请由房主选择测试场任务包";
    }
    return true;
}
void StrategyPaint(uigpu::Painter& p,const worldmapui::Frame&,void*) noexcept {
    if(drawn.strategyOn)armory::Paint(p,*labels,*strategyDraw,drawn.lang,frame);
}
bool InstallWorldMap() noexcept {
    worldmapui::SetUpdateHook(&StrategyInput,nullptr);
    worldmapui::SetDrawHook(&StrategyPaint,nullptr);
    for(const Sig& s:kSigs)
        if(!Matches(s.rva,s.bytes,s.size)) {
            Log("HOOK worldmap REFUSED: the code at EDF+0x%X is not as expected: the mission select stays stock (the list)",s.rva);
            return false;
        }
    bool mouseChanged=false;
    if(!edf::RedirectCall(image+kVerticalMouseCall,image+kVerticalMouse,reinterpret_cast<void*>(&VerticalListMouse),mouseChanged))
        return false;
    // The destructor first (a new select at a dead one's address must not inherit its state), then the draw, then the
    // update (which hides the list): a later slot that fails leaves the earlier ones inert.
    if(!Chain(kGoneSlot,kGone,reinterpret_cast<void*>(&GoneHook),nextGone,"destructor") ||
       !Chain(kDrawSlot,kDraw,reinterpret_cast<void*>(&DrawHook),nextDraw,"Draw") ||
       !Chain(kUpdateSlot,kUpdate,reinterpret_cast<void*>(&UpdateHook),nextUpdate,"OnUpdate"))return false;
    Log("HOOK worldmap select chained (vtable 0x18052E8 slots 1, 2, 5): the list becomes the world map once a select opens");
    // Each on its own (a mismatch leaves that part out, not the map): the difficulty in place, 本关出动.
    difficultyOk=AllMatch(kDifficultySigs);
    if(!difficultyOk)Log("HOOK worldmap: the difficulty's code is not as expected: shown on the map, not changed there");
    themeOk=AllMatch(kThemeSigs);
    lookOk=themeOk && AllMatch(kLookSigs);
    soundOk=AllMatch(kSoundSigs);
    if(!themeOk)Log("HOOK worldmap: the mission column reader is not as expected: every screen keeps the base look");
    if(!lookOk)Log("HOOK worldmap: the mission background / BGM code is not as expected: 整备 does not switch them");
    if(!soundOk)Log("HOOK worldmap: the UI sound code is not as expected: the plugin screens are silent");
    launchOk=AllMatch(kLaunchSigs) && Chain(kInvokeSlot,kInvoke,reinterpret_cast<void*>(&InvokeHook),nextInvoke,"confirm callback");
    if(!launchOk)Log("HOOK worldmap: the select's confirm callback is not as expected: 本关出动 is shown, not switched in");
    skipDiffOk=launchOk && difficultyOk && AllMatch(kSkipDiffSigs);
    Log("HOOK worldmap offline difficulty skip=%d",skipDiffOk);
    return true;
}

}  // namespace crew
