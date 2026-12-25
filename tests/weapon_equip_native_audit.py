"""The 整备 weapons page against the game's own files (read only): src/weapon_equip_signatures.inc is EDF.dll's code,
the 3D preview's OnMessage sends message 4 where docs/re/weapon-select-re.md says, and the generated weapon data
(src/weapon_series.inc, tools/gen_weapon_series.py) is the game's: SoldierInit's slot rules, the stock rows' names and
order (WEAPONTABLE), the description panel's formatting (0xD9B80: the rank table and number formats
wlist::FormatSpecParam repeats), their Chinese names (WEAPONTEXT.SC / .CN into docs/data/weapon-names-zh.csv) and their levels (col4 with
GetRow's formula). The EDF.dll as the argument (else the game gamedir finds); without one: the source checks only."""
from __future__ import annotations

import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, '..')

import gamedir  # noqa: E402

checks = 0
failed = 0


def check(ok: bool, what: str) -> None:
    global checks, failed
    checks += 1
    if not ok:
        failed += 1
        print('FAIL', what)


def audit_source() -> None:
    """weapon_equip.cpp's constants are the ones the signatures pin."""
    import weapon_equip_sigs as sigs
    import custom_request_names
    with open(os.path.join(ROOT, 'src', 'hudtext.inc'), encoding='utf-8') as f:
        hud = f.read()
    for family, label in (('mech', 'roomCustomMechEquipment'), ('vehicle', 'roomCustomGroundEquipment'),
                          ('crawler', 'roomCustomCrawlerEquipment')):
        names = ','.join(f'L"{custom_request_names.display_name(lang, family)}"' for lang in ('EN', 'SC', 'CN', 'JA'))
        check(f'HUDTEXT({label},{names})' in hud, f'{family} has the same four names in the vehicle and equipment menus')
    with open(os.path.join(ROOT, 'src', 'weapon_equip.cpp'), encoding='utf-8') as f:
        text = f.read()
    rvas = {rva for rva, _, _ in sigs.SIGNATURES}
    for name in ('kRowCount', 'kGetRow', 'kFindRow', 'kLevelCap', 'kNodeChild', 'kNodeDouble', 'kNodeCount',
                 'kNodeString', 'kNodeIsArray', 'kSpecEval', 'kTextLoad', 'kClassCount', 'kClassSlots', 'kClassName'):
        m = re.search(rf'{name}=0x([0-9A-F]+)', text)
        check(bool(m) and int(m.group(1), 16) in rvas, f'weapon_equip.cpp {name} is a signed function')
    for const in ('kGsCapOn=0x14FC8', 'kGsEquipped=0x6E98', 'kGsPlayerStride=0x3E60', 'kGsClassStride=0x18',
                  'kGsClass=0x6E90', 'kRowLevel=0x20', 'kGsText=0xD0', 'kCfgClasses=0x20'):
        check(const in text, f'weapon_equip.cpp {const}')
    with open(os.path.join(ROOT, 'src', 'mission_armor_floor.cpp'), encoding='utf-8') as f:
        armor = f.read()
    check('kArmorWriteSite=0x77387D' in armor and 'kWriteInteger=0x12B5580' in armor,
          'the armor floor runs at the shared integer field writer')
    redirected_sites = {int(site, 16) for site in re.findall(r'\{0x([0-9a-fA-F]+),\w+,reinterpret_cast<void\*>', armor)}
    check(redirected_sites and redirected_sites.isdisjoint({0x78EE4F, 0x78D6FA}),
          'the standalone sender and the Coop packet-fit relay retain ownership of their call sites')
    # The offline level cap (docs/re/weapon-level-cap-re.md §4b): GS+0x14FC8 stays the game's own (written only by the
    # room UI and the session); the plugin decides offline in its own predicates instead of writing it.
    check(not re.search(r'Put<[^>]*>\(\s*gs\s*,\s*kGsCapOn', text) and 'SyncOfflineCapFlag' not in text,
          'weapon_equip.cpp never writes the stock cap flag GS+0x14FC8')
    for const in ('kPredicateSlot=0x1806928', 'kPredicateStock=0x8BC850', 'kHqOverCap=0x95B1E0',
                  'kHqOverCapCalls[]={0x885603,0x8AD203}', 'kPredicateSkip=0x8B43F6'):
        check(const in text, f'weapon_equip.cpp {const}')
    check('kStockArmorCap=0xE06B0' in armor and 'kProgress=0xD7B60' in armor and
          'kMemberOnline=0x68,kMemberContent=0x74,kMemberType=0x80' in armor,
          'mission_armor_floor.cpp reads the online twin mode\'s armor cap through 0xE06B0')


def audit_code(img: bytes) -> None:
    import struct

    import weapon_equip_sigs as sigs
    with open(sigs.INC, encoding='utf-8') as f:
        check(f.read() == sigs.render(img), 'weapon_equip_signatures.inc is EDF.dll\'s code (rerun tools/weapon_equip_sigs.py)')

    def rel(at: int, size: int) -> int:   # the target of a call / jmp rel32 (size: the instruction's length)
        return at + size + struct.unpack_from('<i', img, at + size - 4)[0]
    check(rel(0xD887B, 5) == 0xE2710 and rel(0xD96C1, 5) == 0xD81E0,
          'stock level cap tail and drop generator use the hooked cap and native candidate filter')
    check(struct.unpack_from('<f', img, rel(0xD9671, 8)) == struct.unpack('<f', bytes.fromhex('CDCC4C3D')),
          'the native starred-drop allowance is five percent of the curve span, at least 0.05')
    for site in (0x78EE4F, 0x78D6FA):
        check(rel(site, 5) == 0x773840, f'sortie sender or relay at {site:#x} serializes the armor record')
    check(img[0x77385A:0x773860] == bytes.fromhex('4c8bf2418bd9') and
          img[0x77386D:0x77387D] == bytes.fromhex('418b562485db78053bda0f4cd3488bcf') and
          rel(0x77387D, 5) == 0x12B5580,
          'shared serializer holds the record in R14, cap in EBX, and writes the upper-clamped armor in EDX')
    for site in (0x5A40CB, 0x883D1E, 0x88437D, 0x884820):
        check(rel(site, 5) == 0xDE250, f'player creation or equipment status at {site:#x} uses class HP')
    check(rel(0x7480AC, 5) == 0xD7BD0, 'room member publishes the current player slot and class HP')
    check(img[0xDC7E0:0xDC7EC] == bytes.fromhex('33ff488bcee8e66c000085c0') and
          rel(0xDC7E5, 5) == 0xE34D0 and img[0xDC7C9:0xDC7CE] == bytes.fromhex('41832484fe') and
          img[0xDC839:0xDC840] == bytes.fromhex('418b86686e0000'),
          'request permissions run after DLC ownership revocation and before native slot validation')
    check(img[0x70D862:0x70D86C] == bytes.fromhex('4532ffe8669ebbff84db') and rel(0x70D865, 5) == 0x2C76D0
          and rel(0x2C77CB, 5) == 0x2CA580, 'script result hook returns after the source weapons gain their stars')
    check(rel(0x8B5181, 7) == 0x20B2890 and rel(0x8B5188, 5) == 0xD92B0
          and img[0xD92B0:0xD92BA] == bytes.fromhex('4c8b81e0000000498bc8'),
          'custom mission-pack requests use the native equipment menu content entitlement predicate')
    check(rel(0x8BB9EC, 5) == 0x119D1B0 and img[0x8BB9E4:0x8BB9E9] == b'\xBA\x04\x00\x00\x00',
          'msg 4 sender: 0x119D1B0(system, 4, payload)')
    check(rel(0x8BB972, 7) == 0x20B2960, 'msg 4 sender: the UI system pointer at EDF+0x20B2960')
    check(rel(0x8BDA4D, 5) == 0x8BB920, 'confirm calls the msg 4 sender')
    # The class table (docs/re/newclass/equip.md): the count is [[cfg+0x20]+4]; the name is 0xE3580's key through the
    # text lookup 0x7A3500 on GS+0x130.
    check(img[0xE34D0:0xE34D8] == bytes.fromhex('488B41208B4004C3'), 'class count: mov rax,[rcx+0x20]; mov eax,[rax+4]; ret')
    check(img[0xE3680:0xE3684] == bytes.fromhex('4C8B4920') and img[0xE369C:0xE36A1] == bytes.fromhex('8B441034C3'),
          'slot count: [cfg+0x20], the class element +0x34')
    check(rel(0x959176, 7) == 0x20B2890 and img[0x95917D:0x959184] == bytes.fromhex('4881C130010000') and
          rel(0x959184, 5) == 0xE3580 and rel(0x959197, 5) == 0x7A3500,
          'class name: 0xE3580(GS+0x130, class), jmp 0x7A3500')
    check(rel(0x8BC86A, 5) == 0xD8850 and rel(0x8BC85A, 7) == 0x20B2890, 'cap predicate: 0xD8850(GS)')
    check(struct.unpack_from('<f', img, 0x1765A14)[0] == 0.25 and struct.unpack_from('<f', img, 0x1765A68)[0] == 100.0,
          'GetRow level constants 0.25f, 100.0f')
    check(rel(0xE20BF, 8) == 0x1765A14 and rel(0xE20CB, 8) == 0x1765A68, 'GetRow multiplies by those constants')
    # The 3D preview's OnMessage jump table (0x93B320): id 4 has a case of its own (docs/reviews/room-3d-preview-re.md).
    table = 0x93C2E4
    cases = [struct.unpack_from('<I', img, table + 4 * i)[0] for i in range(8)]
    check(bytes.fromhex('8D42FD83F807') in img[0x93B320:0x93B380] and 0x93B320 < cases[1] < table and
          cases.count(cases[1]) == 1, 'preview OnMessage: message 4 (index 1) has a case of its own')


def audit_offline_cap(base: int, img: bytes) -> None:
    """The offline level cap's hooks: the predicate slot, the tint predicate's only two calls, the attach branch, and
    the stock writers of GS+0x14FC8 being the four docs/re/weapon-level-cap-re.md §2 lists (the plugin writes none)."""
    import struct

    def rel(at: int) -> int:
        return at + 5 + struct.unpack_from('<i', img, at + 1)[0]
    check(struct.unpack_from('<Q', img, 0x1806928)[0] - base == 0x8BC850,
          'HUiHQWeaponSelect lambda_1 _Func_impl vtable 0x1806918 slot 2 is the cap predicate 0x8BC850')
    check(img[0x8B43F8:0x8B43FB] == b'\x48\x8D\x05' and 0x8B43FF + struct.unpack_from('<i', img, 0x8B43FB)[0] == 0x1806918,
          'the weapon page builds the predicate from that vtable (lea at 0x8B43F8)')
    check(img[0x8B43F6:0x8B43F8] == b'\x74\x4F', 'offline (member 8 zero) jumps over the predicate at 0x8B43F6')
    check(all(img[s] == 0xE8 and rel(s) == 0x95B1E0 for s in (0x885603, 0x8AD203)),
          '0x95B1E0 is called at 0x885603 and 0x8AD203')
    calls = [m.start() for m in re.finditer(rb'[\xE8\xE9]', img)
             if m.start() + 5 <= len(img) and rel(m.start()) == 0x95B1E0]
    check(calls == [0x885603, 0x8AD203], f'0x95B1E0 has no other direct call or jump ({[hex(c) for c in calls]})')
    writes = sorted(m.start() for m in re.finditer(rb'\xC6\x80\xC8\x4F\x01\x00[\x00\x01]|\x88\x90\xC8\x4F\x01\x00', img))
    check(writes == [0x786A62, 0x786A80, 0x8F2747, 0x9016FF],
          f'the stock writers of GS+0x14FC8 are 0x786A62 / 0x786A80 / 0x8F2747 / 0x9016FF ({[hex(w) for w in writes]})')


def audit_spec(base: int, img: bytes) -> None:
    """0xD9B80's rank table and number formats are the ones weapon_list_logic.h repeats."""
    import struct

    def refs(lo: int, hi: int, target: int) -> bool:   # a rip-relative disp32 in [lo, hi) that points at target
        return any(i + 4 + struct.unpack_from('<i', img, i)[0] == target for i in range(lo, hi - 4))

    def wide(rva: int) -> str:
        end = rva
        while img[end:end + 2] != b'\x00\x00':
            end += 2
        return img[rva:end].decode('utf-16le')
    with open(os.path.join(ROOT, 'src', 'weapon_list_logic.h'), encoding='utf-8') as f:
        text = f.read()
    body = re.search(r'kSpecRanks\[21\]=\{(.*?)\};', text, re.S)
    ours = [(lab, float(v)) for lab, v in re.findall(r'\{L"([^"]+)",([0-9.]+)f\}', body.group(1))] if body else []
    table = 0x1767DE0
    stock = []
    for i in range(21):
        ptr, below = struct.unpack_from('<Qf', img, table + 16 * i)
        stock.append((wide(ptr - base), below))
    check(len(ours) == 21 and all(a == b and struct.unpack('<f', struct.pack('<f', x))[0] == y
                                  for (a, x), (b, y) in zip(ours, stock)), 'kSpecRanks is EDF.dll 0x1767DE0')
    check(refs(0xD9EC0, 0xD9EE0, table), 'type 3 searches 0x1767DE0')
    for rva, fmt in ((0x1767FA0, '%.3f'), (0x1767FB0, '%.2f'), (0x1767FC0, '%.1f'), (0x1765CE0, '%d')):
        check(wide(rva) == fmt and refs(0xD9B80, 0xDA100, rva) and f'L"{fmt}"' in text, f'0xD9B80 formats with {fmt}')


def audit_data(game) -> None:
    import dsgo
    import gen_weapon_series as gen
    import sgo
    config = sgo.load(data=game.read('DEFAULTPACKAGE', 'CONFIG.SGO'))
    have = tuple(tuple((s[0], tuple(s[2]), bool(s[3])) for s in c[4]) for c in config['SoldierInit'])
    check(have == gen.STOCK_SLOTS, 'gen_weapon_series STOCK_SLOTS is CONFIG.SGO SoldierInit')
    table = dsgo.parse(game.read('WEAPON', 'WEAPONTABLE.SGO')).root.get('table').items
    stock = gen.stock_rows()
    check(len(table) == len(stock) == gen.STOCK_ROWS, 'stock row count')
    names = [r.items[0] for r in table]
    check([r['id'] for r in stock] == names, 'weapons.csv rows are WEAPONTABLE\'s, in order')
    levels = [r.items[4] for r in table]
    check(all(gen.shown_level(float(lv)) == gen.shown_level(r['raw']) for lv, r in zip(levels, stock)),
          'stock levels are col4 through GetRow\'s formula')
    for lang, k in (('SC', 1), ('CN', 2)):
        text = [r.items[0] for r in dsgo.parse(game.read('WEAPON', f'WEAPONTEXT.{lang}.SGO')).root.get('text_table').items]
        check(text == [r['names'][k] for r in stock], f'weapon-names-zh.csv {lang} is WEAPONTEXT.{lang}')


def main() -> int:
    audit_source()
    # An EDF.dll path as the argument (ctest: EDF6_NATIVE_DLL; its directory is the game's), else the game gamedir finds.
    arg = sys.argv[1] if len(sys.argv) > 1 and sys.argv[1] else ''
    game_dir = os.path.dirname(os.path.abspath(arg)) if arg else gamedir.find()
    dll = arg or (os.path.join(game_dir, 'EDF.dll') if game_dir else '')
    if dll and os.path.isfile(dll):
        import room_preview_sigs
        import rootcpk
        pe, img = room_preview_sigs.image(dll)
        audit_code(img)
        audit_spec(pe.OPTIONAL_HEADER.ImageBase, img)
        audit_offline_cap(pe.OPTIONAL_HEADER.ImageBase, img)
        audit_data(rootcpk.Game(game_dir))
    else:
        print('weapon_equip_native_audit: no game; EDF.dll / Root.cpk checks skipped')
    print(f'weapon_equip_native_audit: {checks - failed}/{checks} checks passed')
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
