"""Source guard: every plugin-made bullet goes through the model-list check (docs/re/plugin-bullet-model-re.md).

FireMade (src/edf41classes.cpp) builds an InitParam with no model (+0x190), so the bullet it spawns must leave the
manager's per-frame model list when its class poses an unchecked model; doing it in FireMade covers every caller
(Blast, QuietBlast, DevShoot, the 4.1 classes' guns), not only the blasts.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
src = (ROOT / 'src' / 'edf41classes.cpp').read_text(encoding='utf-8')
fails = []

m = re.search(r'\nbool FireMade\(.*?\n\}', src, re.S)
if not m:
    fails.append('FireMade not found')
else:
    fire = m.group(0)
    if 'return LeaveModelList(object,b.life);' not in fire:
        fails.append('FireMade must end with return LeaveModelList(object,b.life)')
    if 'edf41bullet::GivesModel(b.life,' not in fire:
        fails.append('FireMade must give a multi-frame bullet its model (edf41bullet::GivesModel)')
    if fire.count('image+kSpawn') != 1:
        fails.append('FireMade must spawn exactly once')
    if 'MakeShotModel(param,b.modelWeapon,factory)' not in fire:
        fails.append('FireMade must prepare an independent pose for a live weapon')
dev = re.search(r'\nvoid DevShoot\(.*?\n\}', src, re.S)
if not dev or not all(s in dev.group(0) for s in
                      ('Cfg().edf41DevShootModel', 'HeldGrenadeWeapon(shooter)', 'b.modelWeapon=weapon', 'Fire(shooter,m,b)')):
    fails.append('the equipped grenade weapon must reach the multi-frame model path from DevShoot')
leave = re.search(r'\nbool LeaveModelList\(void\* bullet,std::int32_t life=1\) noexcept \{.*?\n\}', src, re.S)
if not leave:
    fails.append('LeaveModelList not found')
else:
    body = leave.group(0)
    for need in ('edf41bullet::PoserOf(', 'edf41bullet::MustLeaveModelList(', 'edf41bullet::LosesSlot3(', 'image+kClearListFlags', 'vt+0x18'):
        if need not in body:
            fails.append(f'LeaveModelList lacks {need}')
if len(re.findall(r"\bLeaveModelList\(", src)) != 2:   # its definition and FireMade's call: no caller-side copies
    fails.append(f'LeaveModelList( appears {len(re.findall(r"\bLeaveModelList\(", src))} times, want 2 (definition + FireMade)')
spawns = [s for s in re.findall(r'image\+kSpawn\)', src)]
if len(spawns) != 1:
    fails.append(f'{len(spawns)} bullet spawns in edf41classes.cpp: route every one through FireMade')
if '#include "edf41_bullet_model_logic.h"' not in src:
    fails.append('edf41classes.cpp must include edf41_bullet_model_logic.h')

if fails:
    for f in fails:
        print('FAIL:', f)
    raise SystemExit(1)
print('edf41_bullet_model_guard: ok')
