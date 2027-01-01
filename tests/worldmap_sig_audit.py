"""The world map select's code checks (src/worldmap.cpp InstallWorldMap) against the real EDF.dll, read as a file (never
loaded, the game never touched): every signature it compares is the bytes at its address, the three vtable slots it
chains hold the stock functions in the file (the plugin reads the live values and chains whatever is there), and the
offsets and calls the comments name are in the instructions the signatures cover. An EDF.dll path as the argument, else
the game gamedir finds; exit 77 (skipped) without one."""
from __future__ import annotations

import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

path = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1] else None
if not path:
    try:
        import gamedir
        path = os.path.join(gamedir.find_or_dev(), 'EDF.dll')
    except Exception:
        path = None
if not path or not os.path.isfile(path):
    print('SKIP: no EDF.dll')
    raise SystemExit(77)
import pefile  # noqa: E402

pe = pefile.PE(path, fast_load=True)
if pe.FILE_HEADER.TimeDateStamp != 0x678CCB46:
    print(f'SKIP: EDF.dll {pe.FILE_HEADER.TimeDateStamp:#x} is not the one the signatures are for')
    raise SystemExit(77)
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
src = open(os.path.join(ROOT, 'src', 'worldmap.cpp'), encoding='utf-8').read()
header = open(os.path.join(ROOT, 'src', 'worldmap.h'), encoding='utf-8').read()
checks = 0


def check(ok: bool, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


def rel(at: int, size: int, disp: int) -> int:
    """The target of the rip-relative operand at `at` (an instruction of `size` bytes, its disp32 at +disp)."""
    return at + size + struct.unpack_from('<i', img, at + disp)[0]


consts = {m[0]: int(m[1], 16) for m in re.findall(r'\b(k\w+)=(0x[0-9A-Fa-f]+)\b', src + header)}
arrays = {name: bytes(int(b, 16) for b in re.findall(r'0x([0-9A-Fa-f]{2})', body))
          for name, body in re.findall(r'const unsigned char (k\w+Sig)\[\]=\{([^}]*)\};', src, re.S)}
uses = re.findall(r'\{(k\w+|0x[0-9A-Fa-f]+),(k\w+Sig),sizeof\(\2\)\}', src)
check(len(arrays) >= 18 and len(uses) == len(arrays), f'every signature array is checked once: {len(arrays)} arrays, {len(uses)} uses')
for rva_text, name in uses:
    rva = int(rva_text, 16) if rva_text.startswith('0x') else consts[rva_text]
    want = arrays[name]
    check(img[rva:rva + len(want)] == want, f'{name} at {rva:#x}: {img[rva:rva + len(want)].hex(" ")} != {want.hex(" ")}')

# The vtable 0x18052E8 (ui::HUiHQMissionSelect): slots 1, 2, 5 hold the functions the plugin chains.
vt = 0x18052E8
for slot, stock, index in (('kUpdateSlot', 'kUpdate', 1), ('kDrawSlot', 'kDraw', 2), ('kGoneSlot', 'kGone', 5)):
    check(consts[slot] == vt + 8 * index, f'{slot} is slot {index} of the vtable')
    value = struct.unpack_from('<Q', img, consts[slot])[0] - base
    check(value == consts[stock], f'{slot} {consts[slot]:#x} holds {value:#x}, not {stock} {consts[stock]:#x}')
# The vtable is the select's: its COL names HUiHQMissionSelect.
col = struct.unpack_from('<Q', img, vt - 8)[0] - base
td = struct.unpack_from('<I', img, col + 12)[0]
name = img[td + 16:td + 16 + 40].split(b'\0')[0]
check(name == b'.?AVHUiHQMissionSelect@ui@@', f'the vtable 0x18052E8 is ui::HUiHQMissionSelect\'s ({name!r})')
# The destructor calls ~HUiHQMissionSelect 0x8A31B0 and deletes the object's 0x920 bytes.
check(rel(0x8A365F, 5, 1) == 0x8A31B0 and struct.unpack_from('<I', img, 0x8A366A)[0] == 0x920, 'slot 5: the dtor + delete 0x920')
# The UI draw executor 0x11A43A0 jumps to slot 2 with rdx the xgl context.
check(0x11A43A0 < 0x11A43EA < 0x11A4400, 'the jmp [rax+10h] is in the draw executor')
# The context's D3D11 context (+8) and viewport (+0x398, 16 bytes copied by movups) as the signatures name them.
check(arrays['kViewportSig'][3:7] == struct.pack('<I', consts['kDrawViewport']), 'the viewport offset')
check(arrays['kDeviceSig'][3] == consts['kDrawDevice'], 'the D3D context offset')
# The update context: +8 the input, +0x10 dt.
check(arrays['kInputSig'][3] == consts['kCtxInput'] and arrays['kDtSig'][5] == consts['kCtxDt'], 'the update context offsets')
# The cursor, the display list and its 0x14-byte entries.
check(arrays['kCursorSig'][3:7] == struct.pack('<I', consts['kCursor']) and
      arrays['kCursorSig'][23:27] == struct.pack('<I', consts['kEntries']) and consts['kEntriesEnd'] == consts['kEntries'] + 8,
      'the cursor +0x778 and the display list +0x798 (std::vector: end at +8)')
check(arrays['kCursorSig'][16:20] == bytes.fromhex('488d1489') and consts['kEntrySize'] == 0x14,
      'lea rdx,[rcx+rcx*4] then *4: 0x14-byte entries')
# The list: [GS]+0x130 the mode config (the constructor's row count reads it), +0xF0 its table handle.
check(rel(0x8A2BC1, 7, 3) == consts['kGameStatus'] and struct.unpack_from('<I', img, 0x8A2BCB)[0] == consts['kModeCfg'],
      'mov rcx,[GS]; add rcx,130h')
check(rel(0x8A2BCF, 5, 1) == consts['kRowCount'], 'then the row count 0xE0650')
check(arrays['kRowCountSig'][3:7] == struct.pack('<I', consts['kListDoc']) and
      arrays['kKeyReadSig'][3:7] == struct.pack('<I', consts['kListDoc']), 'the table handle at +0xF0')
# 0xE0D80 (the row's key): the row's child of the table, its child 2, that node's text.
check(rel(0xE0DBB, 5, 1) == consts['kChildIndex'] and img[0xE0DCA:0xE0DCD] == bytes.fromhex('8d5602') and
      rel(0xE0DD1, 5, 1) == consts['kChildIndex'] and rel(0xE0DE1, 5, 1) == consts['kNodeText'],
      'the key reader: child(row), child(2), text')
# The shown flag every Component's constructor sets.
check(arrays['kShowSig'][2:6] == struct.pack('<I', consts['kShown']), 'the shown flag offset')
# Stage 2: the locked row's title key, read through the text table with 0x7A3500.
check(rel(0x9591AF, 7, 3) == consts['kTextTable'] and rel(0x9591B6, 7, 3) == consts['kNotOpenKey'] and
      rel(0x9591BD, 5, 1) == consts['kTextOf'], 'mov rcx,[texts]; lea rdx,[key]; call 0x7A3500')
key = 'MissionSelect_NotOpenMissionTitle'.encode('utf-16-le') + bytes(2)
check(img[consts['kNotOpenKey']:consts['kNotOpenKey'] + len(key)] == key, 'the key is L"MissionSelect_NotOpenMissionTitle"')
# A row's title: [GS]+0x248 (the TXT list), as 0x958A60 reads it.
check(rel(0x958A66, 7, 3) == consts['kGameStatus'] and arrays['kTitleSig'][13:17] == struct.pack('<I', consts['kTitles']),
      'mov rax,[GS]; mov r10,[rax+248h]')
# The current mission row GS+0x48 (0xDC0B0, called by the cursor refresh 0x8A5B2F) and ModeSave+0 at +0x57A4.
check(arrays['kCurrentSig'][2] == consts['kCurrent'] and rel(0x8A5B2F, 5, 1) == 0xDC0B0, 'GS+0x48 written by the refresh')
# The select's mode bit, the input's repeat mask.
check(arrays['kModeSig'][2:6] == struct.pack('<I', consts['kSelectMode']), 'the confirmable bit +0x7B4')
check(arrays['kRepeatSig'][3:7] == struct.pack('<I', consts['kRepeat']), 'the merged repeat mask +0x4528')
mouse_call = consts['kVerticalMouseCall']
check(img[mouse_call] == 0xE8 and rel(mouse_call, 5, 1) == consts['kVerticalMouse'],
      'the vertical list first calls mouse navigation')
check(img[mouse_call+5:mouse_call+9] == bytes.fromhex('84c0757c'),
      'a false mouse result falls through to direction input')
# The confirm 0x8A85C0 is the constructor's cbRequestMission; 0x8A27B8 calls the focus 0x953350 on this+0x770.
check(img[0x8A27B8:0x8A27BF] == bytes.fromhex('488d8e70070000') and struct.unpack_from('<I', img, 0x8A27BB)[0] == consts['kButtons'] and
      rel(0x8A27BF, 5, 1) == consts['kFocus'], 'the constructor: lea rcx,[rsi+770h]; call 0x953350 (the first focus)')
# The screen's transform the stock draw places the layout by (the slide in / out).
check(rel(0x7FAA0A, 5, 1) == consts['kTransform'], 'HUiBase::Draw calls 0x7F9E90 for its transform')
# Stage 6: the confirm callback's functor (Agent_Object<HUiHQMissionSelect>, vtable 0x1805398) slot 1 is Invoke 0x8A4060,
# its call 0x8A40E9 reads the adj +0x20 and the pmf +0x18; the constructor stores 0x8A85C0 (cbRequestMission) as a pmf.
check(consts['kInvokeSlot'] == 0x1805398 + 8 and
      struct.unpack_from('<Q', img, consts['kInvokeSlot'])[0] - base == consts['kInvoke'], "the functor's slot 1 is Invoke")
check(arrays['kInvokeCallSig'][12] == consts['kFunctorPmf'] and arrays['kInvokeCallSig'][3] == 0x20, 'call [rbp+18h], adj [rbp+20h]')
col = struct.unpack_from('<Q', img, 0x1805398 - 8)[0] - base
td = struct.unpack_from('<I', img, col + 12)[0]
name = img[td + 16:td + 16 + 80].split(b'\0')[0]
check(b'Agent_Object' in name and b'HUiHQMissionSelect' in name, f"the vtable 0x1805398 is the select's Agent_Object ({name!r})")
# The 返回 test in HUiLayout's update: the input offsets the synthesized 返回 sets.
back = arrays['kBackSig']
check(back[11:15] == struct.pack('<I', consts['kInputPressed']) and back[21:25] == struct.pack('<I', consts['kInputPads']) and
      back[28:32] == struct.pack('<I', consts['kPadRecord']) and back[34:38] == struct.pack('<I', consts['kPadPressed']) and
      back[43] == consts['kBackBit'], 'the 返回 bit 0x80 of +0x4524 / pad*0xDD0+0xDBC, pads at +0x4518')
check(consts['kPadRecord'] * 2 + consts['kPadPressed'] < consts['kInputPads'] < consts['kInputCopy'], 'the input copy covers both pads')
# The masks the stripped copy clears sit beside the pressed one: held, pressed, repeat (merged and a pad's).
check(consts['kInputHeld'] + 4 == consts['kInputPressed'] and consts['kRepeat'] == consts['kInputHeld'] + 8 and
      consts['kPadHeld'] + 4 == consts['kPadPressed'] and consts['kPadRepeat'] == consts['kPadPressed'] + 4,
      'held / pressed / repeat at +0x4520 / 4 / 8 and a pad\'s +0xDB8 / C / C0')
# The difficulty: GS+0x4C written by 0xDC0A0, read with GS+0x300 (all five) by the dialog's constructor at 0x88623E.
check(arrays['kDifficultySetSig'][2] == consts['kDifficulty'] and rel(0x88623E, 7, 3) == consts['kGameStatus'] and
      arrays['kDifficultyReadSig'][9] == consts['kDifficulty'] and
      arrays['kDifficultyReadSig'][12:16] == struct.pack('<I', consts['kAllDifficulties']),
      'mov [rcx+4Ch],edx; mov rax,[GS]; mov ecx,[rax+4Ch]; cmp byte [rax+300h],0')
text = next(s for s in pe.sections if s.Name.rstrip(b'\0') == b'.text')
lo, hi = text.VirtualAddress, text.VirtualAddress + text.Misc_VirtualSize
want = consts['kSetDifficulty']
callers = [m.start() for m in re.finditer(rb'\xE8', img[lo:hi]) if lo + m.start() + 5 <= hi and
           rel(lo + m.start(), 5, 1) == want]
check(len(callers) >= 1, f'0xDC0A0 is called ({len(callers)} call sites)')
# The mission's look (docs/re/worldmap-select-re.md §12): 0x840A30(row) reads column 7 (0xE0950 on [GS]+0x130) and posts it
# to HUiBG as UI message 0x14; 0x8406E0(row,1) fades its BGM in. The HQ menu and the select's refresh call both so.
look = consts['kMissionLook']
check(rel(look + 6, 7, 3) == consts['kGameStatus'] and struct.unpack_from('<I', img, look + 16)[0] == consts['kModeCfg'] and
      rel(look + 20, 5, 1) == consts['kTheme'], '0x840A30: mov rcx,[GS]; add rcx,130h; call 0xE0950 (column 7)')
check(img[look + 0x35:look + 0x3A] == bytes.fromhex('ba14000000') and rel(look + 0x3A, 5, 1) == 0x119D1B0,
      'then mov edx,14h; call 0x119D1B0 (the UI message to HUiBG)')
for site, target, before in ((0x89F2DF, 'kMissionLook', '8bcb'), (0x89F2E8, 'kMissionBgm', 'b2018bcb'),
                             (0x8A5A79, 'kMissionLook', '8b0c88'), (0x8A5AA7, 'kMissionBgm', 'b2018b0c88')):
    pre = bytes.fromhex(before)
    check(img[site] == 0xE8 and rel(site, 5, 1) == consts[target] and img[site - len(pre):site] == pre,
          f'{site:#x}: the stock calls {target} with ecx=row' + (', dl=1' if pre[0] == 0xB2 else ''))
# The stock UI sound: 0x83FA09 mov rcx,[SeManager]; call 0x7B2860, its name in rdx, r8 null.
check(rel(0x83FA09, 7, 3) == consts['kSeManager'] and rel(0x83FA10, 5, 1) == consts['kSound'] and
      img[0x83F9FF:0x83FA02] == bytes.fromhex('4533c0'), '0x83FA09: xor r8d,r8d; ...; mov rcx,[0x20B2950]; call 0x7B2860')
names = ['カーソル移動', '決定', 'キャンセル']
check(img[rel(0x83FA02, 7, 3):][:len(names[0]) * 2 + 2] == names[0].encode('utf-16-le') + b'\0\0',
      'the stock passes L"カーソル移動" there')
for n in names:
    check(n.encode('utf-16-le') + b'\0\0' in img, f'the SE name {n!r} is in EDF.dll')
    check(''.join(f'\\u{ord(c):04x}' for c in n) in src, f'the plugin plays {n!r} by that name')
print(f'worldmap_sig_audit: {checks} checks passed')
