"""The code the 整备 weapons page's equip rests on (src/weapon_equip.cpp, docs/re/weapon-select-re.md), as byte signatures
read from EDF.dll (TimeDateStamp 0x678CCB46): writes src/weapon_equip_signatures.inc. tests/weapon_equip_native_audit.py
checks the .inc against the game's EDF.dll and the generated weapon data against the game's tables.

The functions weapon_equip.cpp calls, and the stock weapon select screen's code whose rules it repeats (a change there
means the rules may have changed: the module stays off). The stock msg 4 sender stays listed as the reference of the
payload roompreview::ShowPlayerWeapon sends (weapon_equip.cpp itself sends no message).

    python tools/weapon_equip_sigs.py [EDF.dll]
"""
from __future__ import annotations

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import room_preview_sigs  # noqa: E402  (image(): the TimeDateStamp check)

INC = os.path.join(HERE, '..', 'src', 'weapon_equip_signatures.inc')

# (rva, size, what it holds)
SIGNATURES: tuple[tuple[int, int, str], ...] = (
    # Called.
    (0x0E23F0, 0x14, 'WeaponTable RowCount(cfg): [cfg+0x188] the table node'),
    (0x0E1CF0, 0x1B, 'WeaponTable GetRow(cfg, Row* out, id): no bounds check'),
    (0x0E1BA0, 0x14, 'WeaponTable FindRow(cfg, const wchar_t*): -1 when not there'),
    (0x0E20B9, 0x28, 'GetRow: +0x20 = max(0, (int)(col4 * 0.25f * 100.0f)), the level shown and capped'),
    (0x0D8850, 0x30, 'the weapon level cap (GS): difficulty GS+0x4C, progress 0xD7B60, jmp 0xE2710'),
    # The stock description panel's spec reading (0xD8A90), called by ReadSpec.
    (0x052DE0, 0x1A, 'SGO node child index (node*, i): no bounds check'),
    (0x052F50, 0x21, 'SGO node number as double (node*)'),
    (0x053060, 0x1F, 'SGO node child count (node*)'),
    (0x0551E0, 0x22, 'SGO node wide string (node*)'),
    (0x0D91C0, 0x1E, 'SGO node is an array (kind 3); a null doc is not'),
    (0x0D7CE0, 0x23, 'spec param (out {f32 value, u32 type, u8 star, u8 max, u32 isFloat}, node*, u8 stars[8])'),
    (0x0D9350, 0x2D, 'WEAPONTEXT text_table loaded into GS+0xD0 (GS)'),
    (0x0D8AC8, 0x30, 'description panel: handle GS+0xD0, 0xD9350(GS) when null'),
    # The stock formatting (0xD9B80) wlist::FormatSpecLine repeats.
    (0x0D9E04, 0x2C, "format: '$' then a digit d: child d+2 through 0xD7CE0; otherwise both skipped"),
    (0x0D9EC0, 0x20, 'format: type 3, upper_bound over the 21 {label, f32} at 0x1767DE0'),
    (0x0D9F49, 0x2D, 'format: types 6 / 7 60/round(v); isFloat 0 "%d" of round(v)'),
    # The stock screen (HUiHQWeaponSelect) whose rules the write repeats.
    (0x8BC850, 0x29, 'the cap predicate: byte GS+0x14FC8 && (unsigned)level > 0xD8850(GS)'),
    (0x8B5145, 0x3C, 'list build: +0xE528 (the slot may repeat) 0: an item in the class\'s other slots (and not this '
                     'slot\'s) gets state 2 at +0x4F4'),
    (0x8BD7E3, 0x20, 'confirm: the snapshot written back, memcpy(target ?: GS+0x6E68, this+0x800, 0xDCE8)'),
    (0x8BDA26, 0x36, 'confirm: 0x8BB920(this, &player +0x7B0, _, &slot +0x7B4, &row), +0xE628 = 1, close 0x7E2EB0'),
    (0x8BB939, 0xB8, 'msg 4 sender: payload {player, slot, row, class (snapshot +0x828)}, 0x119D1B0(system = '
                     '[0x20B2960] - 0x88, 4, &payload)'),
    # The class table (cfg = GS+0x130, [cfg+0x20] SoldierInit: docs/re/newclass/equip.md), called: how many classes the
    # pages show (the plugin's 4 / 5 once soldier_classes put them in), their slots and the new classes' names.
    (0x0E34D0, 0x08, 'class count (cfg): [[cfg+0x20]+4], the SoldierInit element count'),
    (0x0E3680, 0x21, 'slot count (cfg, class): the element count of SoldierInit[class][4], no bounds check'),
    (0x959170, 0x2C, 'class display name (class): 0xE3580 (GS+0x130) the name key SoldierInit[class][1], jmp 0x7A3500 '
                     'the text lookup; no bounds check'),
    (0x0E2710, 0x20, 'stock cap (cfg, difficulty, progress); negative preserves unlimited modes'),
    (0x0E0650, 0x10, 'mission count of the active list (cfg)'),
    (0x0E26C0, 0x49, 'read the mode difficulty drop curve (cfg, float[3], difficulty)'),
    (0x0D81E0, 0x16, 'native weapon drop candidates (GS, out, min, max, star allowance, class)'),
    (0x0417B0, 0x1F, 'release native vector of four-byte weapon indices'),
    (0x0D9671, 0x55, 'drop generator computes the starred allowance and calls the candidate filter'),
    (0x786A4E, 0x16, 'room switch plus stock cap > 0 sets the room equip flag'),
    (0x0D8130, 0x30, 'active difficulty and mission progress yield the room armor cap in pickup counts'),
    (0x0E3470, 0x30, 'class initial HP (cfg, class)'),
    (0x0E34A0, 0x30, 'class HP per armor pickup (cfg, class)'),
    (0x0DE250, 0x5A, 'convert armor pickups to HP using initial HP and class gain'),
    (0x0D7BD0, 0x58, 'selected HP for a local slot and class, from the saved number of pickups'),
    (0x77386D, 0x15, 'serialize selected armor pickups from record +0x24 after the room cap'),
    (0x78EB20, 0x14, 'initial sortie record +4 is the player class'),
    (0x5A40CB, 0x39, 'player construction converts armor and sets maximum HP and initial HP'),
    # The offline level cap (docs/re/weapon-level-cap-re.md §4b-4c): the weapon page attaches the cap predicate only when
    # ModeList member 8 is non-zero (0x8B43F6 je; patched to nops); the HQ status / list tint predicate 0x95B1E0 (its
    # two calls redirected); the stock armor cap reads only the mode node at cfg+0x18; the mission progress.
    (0x8B43D3, 0x23, 'weapon page: GS+0x38 mode, member 8 (+0x68) compared; the je at 0x8B43F6 (patched) not signed'),
    (0x95B1E0, 0x29, 'HQ over-cap tint predicate (level): byte GS+0x14FC8 && (unsigned)level > 0xD8850(GS)'),
    (0x0E06B0, 0x20, 'stock armor cap (cfg, difficulty, progress): only the mode node cfg+0x18, member 7'),
    (0x0D7B60, 0x2C, 'mission progress (GS): GS+0x48 / (rows - 1), 0 at one row or fewer'),
)


def render(img: bytes) -> str:
    lines = ['// Generated by tools/weapon_equip_sigs.py from EDF.dll 0x678CCB46: do not edit. (weapon_equip.cpp CheckCode)']
    for i, (rva, size, what) in enumerate(SIGNATURES):
        data = ','.join(f'0x{b:02X}' for b in img[rva:rva + size])
        lines.append(f'// {what}')
        lines.append(f'constexpr unsigned char kSig{i}[]={{{data}}};')
    lines.append('constexpr Signature kSignatures[]={')
    lines += [f'    {{0x{rva:X},kSig{i},sizeof(kSig{i})}},' for i, (rva, _, _) in enumerate(SIGNATURES)]
    lines.append('};')
    return '\n'.join(lines) + '\n'


def main(argv: list[str]) -> int:
    import gamedir
    path = argv[1] if len(argv) > 1 else os.path.join(gamedir.find_or_dev(), 'EDF.dll')
    _, img = room_preview_sigs.image(path)
    with open(INC, 'w', encoding='utf-8', newline='\n') as f:
        f.write(render(img))
    print(f'wrote {os.path.normpath(INC)}: {len(SIGNATURES)} signatures')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
