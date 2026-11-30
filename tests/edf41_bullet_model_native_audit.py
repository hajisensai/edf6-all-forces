"""EDF.dll facts src/edf41_bullet_model_logic.h relies on (docs/plugin-bullet-model-re.md).

    python tests/edf41_bullet_model_native_audit.py <EDF.dll>     (exit 77: no supported EDF.dll given)

Static only (pefile + capstone over the file):
  * every poser in kModelPosers: its slot 3 reads the model pointer at modelAt and calls the pose writer 0x1100B90;
  * GrenadeBullet01 (0x17A17E0) and GrenadeBullet01_MapNoDamage (0x17A16E8) share slot 3 0x2648F0;
  * the classes the plugin fires with no model and leaves on the list (their vtables' slot 3) are none of the posers
    and never call 0x1100B90 directly in slot 3;
  * MissileBullet01's render lambda checks its model (cmp qword [rcx+0x1340],0 at 0x269661) before posing.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
if len(sys.argv) != 2 or not Path(sys.argv[1]).is_file():
    print('SKIP: a supported EDF.dll is required (EDF6_NATIVE_DLL)')
    raise SystemExit(77)
if not __debug__:
    raise RuntimeError('assertions must be enabled')
import capstone
import pefile

pe = pefile.PE(sys.argv[1], fast_load=True)
assert pe.FILE_HEADER.TimeDateStamp == 0x678CCB46, hex(pe.FILE_HEADER.TimeDateStamp)
img = pe.get_memory_mapped_image()
base = pe.OPTIONAL_HEADER.ImageBase
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
POSE = 0x1100B90


def slot(vtable: int, i: int) -> int:
    return int.from_bytes(img[vtable + 8 * i:vtable + 8 * i + 8], 'little') - base


def body(rva: int, most: int = 0x600) -> list:
    """The function at rva up to its padding (int3 run) or `most` bytes."""
    out = []
    for i in md.disasm(img[rva:rva + most], rva):
        if i.mnemonic == 'int3':
            break
        out.append(i)
    return out


def calls(ins: list) -> set[int]:
    return {int(i.op_str, 16) for i in ins if i.mnemonic == 'call' and re.fullmatch(r'0x[0-9a-f]+', i.op_str)}


src = (ROOT / 'src' / 'edf41_bullet_model_logic.h').read_text(encoding='utf-8')
posers = [(int(s, 16), int(m, 16), n) for s, m, n in
          re.findall(r'\{(0x[0-9A-Fa-f]+),(0x[0-9A-Fa-f]+),"(\w+)"\}', src)]
assert len(posers) == 7, posers
checks = 0
for s3, model_at, name in posers:
    ins = body(s3)
    assert POSE in calls(ins), (name, hex(s3), 'no direct call to the pose writer')
    assert any(f'+ {hex(model_at)}]' in i.op_str for i in ins), (name, hex(s3), hex(model_at), 'model field not read')
    checks += 2

assert slot(0x17A17E0, 3) == 0x2648F0 and slot(0x17A16E8, 3) == 0x2648F0
checks += 1

plugin_fired = {  # vtable: class (src/edf41*.cpp FireMade callers)
    0x17A00B0: 'LaserBullet02', 0x17A38E8: 'RocketBullet01', 0x17A39A8: 'RocketBullet01_LowLight',
    0x179F818: 'BeamBullet01', 0x17A0A28: 'LightningBullet01', 0x17A0BC0: 'PlasmaBullet01',
    0x17A1348: 'FlameBullet02',
}
poser_slots = {p[0] for p in posers}
for vt, name in plugin_fired.items():
    s3 = slot(vt, 3)
    assert s3 not in poser_slots, (name, hex(s3))
    assert POSE not in calls(body(s3)), (name, hex(s3))
    checks += 2

lam = next(md.disasm(img[0x269661:0x269661 + 16], 0x269661))
assert lam.mnemonic == 'cmp' and '0x1340]' in lam.op_str and lam.op_str.endswith(', 0'), (lam.mnemonic, lam.op_str)
checks += 1
print(f'edf41_bullet_model_native_audit: {checks} checks passed')
