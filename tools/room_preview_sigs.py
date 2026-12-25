"""The code the room / HQ 3D preview rests on (src/room_preview.cpp, docs/reviews/room-3d-preview-re.md), as byte signatures read
from EDF.dll (TimeDateStamp 0x678CCB46): writes src/room_preview_signatures.inc. tests/room_preview_native_audit.py
checks the .inc against the game's EDF.dll and the vtables the hooks chain.

    python tools/room_preview_sigs.py [EDF.dll]
"""
from __future__ import annotations

import os
import sys
from typing import TYPE_CHECKING

if TYPE_CHECKING:
    import pefile

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import gamedir  # noqa: E402

INC = os.path.join(HERE, '..', 'src', 'room_preview_signatures.inc')
TIMESTAMP = 0x678CCB46

# (rva, size, what it holds for the preview)
SIGNATURES: tuple[tuple[int, int, str], ...] = (
    (0x93CE30, 20, 'UiHQ_3DModelView update (slot 1): the hook chains it'),
    (0x93CEC3, 0x3A, 'update: input turn / zoom into +0x2A4 / +0x308 (put back while the menu is open)'),
    (0x93CF99, 0x2C, 'update: the camera interpolates +0x2C0..+0x2F0'),
    (0x93D04A, 0x1E, 'update: +0x3EC fade states'),
    (0x93D0C4, 0x4E, 'update: a finished build (Async +0x9C) taken into +0xE0'),
    (0x93B320, 0x56, 'OnMessage (slot 3): ids 3..10 through the jump table'),
    (0x93B392, 0x17, 'msg 3: Desc at +0x318, class +0x4C, outfit +0x44'),
    (0x93B460, 6, 'msg 3: model type +0x20, selected +0x50'),
    (0x93B4AA, 4, 'msg 3: colour 0 at +0x24'),
    (0x93B4DF, 4, 'msg 3: colour 1 at +0x34'),
    (0x93B6FB, 0x45, 'msg 3: the job posted with the Async at +0xD0'),
    (0x93C202, 0x49, 'msg 5: colour when +0x180 / +0x178 match; writes +0x33C / +0x158'),
    (0x93C24B, 0x14, 'msg 8 / 9: +0x310 up / down'),
    (0x93A2C0, 20, 'deleting destructor (slot 5): the hook chains it'),
    (0x93F910, 0x22, 'the async build (ModelSlot = Async+0x28, Desc*)'),
    (0x93F962, 0x0D, 'build: Desc +0x44 into the slot (+0x98, shown as view +0x178)'),
    (0x93FF00, 0x74, 'build: Desc +0x20 / +0x4C / +0x48 / +0x54 / +0x50 / +0x24 / +0x34'),
    (0x9424A0, 0x60, 'lambda_1 _Do_call: 0x93F910(Async+0x28, this+8), Async +0x9C = 1'),
    (0x942590, 0x60, 'lambda_3 _Do_call: the same'),
    (0x938936, 0x14, 'constructor: player index at +0x2AC'),
    (0x939367, 0x12, 'constructor: the Async at +0xD0'),
    (0x938A77, 0x14, 'constructor: GameStatus at EDF+0x20B2890'),
    (0x03D450, 24, 'std::wstring::assign(ptr, len)'),
    (0x0E1BA0, 20, 'WeaponTable row by name'),
    (0x0D8700, 0x28, 'the player outfit (GS, player)'),
    (0x93AD16, 0x1F, 'model slot load: 0x6BF380(model, ?, doc, L"animation_model", 0) (the unified file hook redirects the call)'),
    (0x6BF3AB, 0x2E, '0x6BF380: the member lookup through table 0x179EBA8[doc tag] (index at query +8, -1 none)'),
    (0x238F90, 0x25, 'member lookup, classic SGO (tag 0)'),
    (0x239060, 0x22, 'member lookup, DSGO (tag 2)'),
    (0x93D188, 0x1E, 'update: SetWorldMatrix(([view+0x120]+0x88)+0xA0, &matrix) (the placement hook redirects the call)'),
    (0x1100B90, 0x10, 'SetWorldMatrix: four movaps rows (the matrix 16-byte aligned)'),
    (0x93B895, 0x3B, 'msg 4: {player, slot, row}: +0x368 = slot, +0x36C[slot] = row, then the Desc rebuilt'),
    (0x93C1C7, 0x35, 'msg 7: {0} / {1, player}: +0x304 = 0 / 1 (this player) / 2 (another: hidden)'),
    (0x93CF1F, 0x22, 'update: +0x30C = 1, 0 when +0x304 is 2 (Draw skips it)'),
    # The squad's views the preview makes (docs/reviews/room-3d-preview-re.md section 6.3): made as HUiHQ3DModel makes its own,
    # killed as the UI system kills any object.
    (0x8783B1, 0x53, 'HUiHQ3DModel 0x8782C0: a view made: createInfo {0x1800508, HQ+0x48 (the UI system), 0, 0, &out, count, index, 1}, new 0x450, 0x938760'),
    (0x87841B, 0x53, 'HUiHQ3DModel: its strong ref of the new view released (uses +8, _Destroy, weaks +0xC)'),
    (0x938760, 20, 'UiHQ_3DModelView constructor (view, createInfo)'),
    (0x9392D6, 7, 'constructor: +0x3EC = 0 (shown)'),
    (0x9393B0, 0x28, 'constructor end: msg 3 {index, class, outfit} to itself (the build posted before the override can arm)'),
    (0x11A3F04, 0x22, 'UI node base constructor 0x11A3EA0: node +0x48 = createInfo +8 (the UI system)'),
    (0x119CDA0, 0x4A, 'UI system: an object registered: under the lock +0x60 into the pending list +0x18, flags |= 0x20'),
    (0x119D2A4, 0x0D, 'UI system frame 0x119D270: the lock +0x60 taken (the pending list moved into the main list)'),
    (0x119D308, 5, 'UI system frame: the lock released before the updates (an object made in an update waits a frame)'),
    (0x11A4450, 0x15, 'Kill: flags |= 1, then slot 4; the system releases its ref the next frame'),
    (0x12D85B0, 9, 'operator new (the deleting destructor frees with the sized delete 0x12D85EC)'),
    (0x11A45F0, 0x15, 'the shared_ptr control block of the view _Destroy: object slot 5 (the deleting destructor), 1'),
    (0x93D1A6, 0x0B, 'update: pose the hands after the body matrix hook'),
    (0x93D1D1, 0x10, 'update: only place hand models at +0x130 while +0x150 is nonzero'),
    (0x93D26E, 0x13, 'update: copy the loaded slot +0xE0 to draw slot +0x1A0'),
    (0x93CCBE, 0x15, 'draw: skip hand models when the copied hand count +0x210 is zero'),
    # The hand pose against the build (docs/reviews/room-3d-preview-re.md section 6.5): the worker rewrites the hand objects the
    # view shares under the Async lock; the pose hook try-locks it as the handoff 0x93D0DB does.
    (0x942500, 0x71, 'lambda_2 _Do_call (msg 4): 0x940100(Async+0x28, slot) under the lock at Async +0 (0x50BC0 / 0x50BE0), +0x9C = 1'),
    (0x050C20, 0x34, 'try-lock guard (guard, CRITICAL_SECTION*): TryEnterCriticalSection; the handoff 0x93D0DB takes the Async with it'),
    (0x941B95, 0x11, 'hand pose 0x941940: a hand whose grip bone +0x150 is 0 skipped'),
    (0x941D0A, 0x19, 'hand pose: +0x150 read again, its matrix +0xB0 / +0xC0 / +0xD0 (null here was report #150)'),
)

# A view made as HUiHQ3DModel makes one: the lea of createInfo +0 (its type pointer), the call of the constructor.
VIEW_CREATE_INFO = (0x8783B1, 0x1800508)
VIEW_CONSTRUCT = (0x8783FF, 0x938760)
VIEW_NEW = (0x8783EA, 0x12D85B0)

# The model matrix call the placement hook redirects (docs/reviews/room-3d-preview-re.md section 6.2): call site, target.
WORLD_MATRIX_CALL = (0x93D1A1, 0x1100B90)
# The hand pose call the pose hook redirects (section 6.5): call site, target.
POSE_HANDS_CALL = (0x93D1AC, 0x941940)
# OnMessage ids the preview sends besides 3 / 5 / 8 / 9: msg 4 (a player weapon) and msg 7 (the view's selection).
MSG_WEAPON = (4, 0x93B895)
MSG_SELECT = (7, 0x93C1C7)

# The model-slot load call the unified file hook redirects (docs/re/unified-model-re.md section 2): call site, target.
MENU_MODEL_CALL = (0x93AD30, 0x6BF380)
# The member lookup table (image VAs at the default base 0x180000000): tag -> function. Tags 0 and 2 are the hook's.
FIND_MEMBER = 0x179EBA8
FIND_MEMBER_ENTRIES = {0: 0x238F90, 1: 0x238DF0, 2: 0x239060}

# vtable slots the hooks chain: (vtable rva, slot, the function the slot holds)
SLOTS: tuple[tuple[int, int, int], ...] = (
    (0x180FA60, 1, 0x93CE30), (0x180FA60, 3, 0x93B320), (0x180FA60, 5, 0x93A2C0),
    (0x180FDB0, 2, 0x9424A0), (0x180FE20, 2, 0x942590),
    # not chained, relied on: msg 4's job (lambda_2) builds under the Async lock the pose hook takes
    (0x180FDE8, 2, 0x942500),
    # not chained, relied on: Kill's slot 4 (a ret) and the view's control block _Destroy
    (0x180FA60, 4, 0x7CAF80), (0x1AE29F8, 0, 0x11A45F0),
)


def image(path: str) -> tuple[pefile.PE, bytes]:
    import pefile   # here, not at import: the audits' source checks use this module's tables without the game (CI has no pefile)
    pe = pefile.PE(path, fast_load=True)
    if pe.FILE_HEADER.TimeDateStamp != TIMESTAMP:
        raise ValueError(f'EDF.dll TimeDateStamp {pe.FILE_HEADER.TimeDateStamp:#x}, not {TIMESTAMP:#x}')
    return pe, pe.get_memory_mapped_image()


def render(img: bytes) -> str:
    lines = ['// Generated by tools/room_preview_sigs.py from EDF.dll 0x678CCB46: do not edit. (room_preview.cpp CheckCode)']
    for i, (rva, size, what) in enumerate(SIGNATURES):
        data = ','.join(f'0x{b:02X}' for b in img[rva:rva + size])
        lines.append(f'// {what}')
        lines.append(f'constexpr unsigned char kSig{i}[]={{{data}}};')
    lines.append('constexpr Signature kSignatures[]={')
    lines += [f'    {{0x{rva:X},kSig{i},sizeof(kSig{i})}},' for i, (rva, _, _) in enumerate(SIGNATURES)]
    lines.append('};')
    return '\n'.join(lines) + '\n'


def main(argv: list[str]) -> int:
    path = argv[1] if len(argv) > 1 else os.path.join(gamedir.find_or_dev(), 'EDF.dll')
    _, img = image(path)
    with open(INC, 'w', encoding='utf-8', newline='\n') as f:
        f.write(render(img))
    print(f'wrote {os.path.normpath(INC)}: {len(SIGNATURES)} signatures')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
