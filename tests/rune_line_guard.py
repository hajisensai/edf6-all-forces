"""Every rune disc's line in src/ at most gpufx_shapes.h kRuneLineMost (a half width, fraction of the radius): wider, the
pattern's lines run into each other and a small circle reads as one bright ring (2026-11-30 「法阵特效的描边是不是太宽了」).
The ether circles' own (runeblade_fx_logic.h kRuneLine) also by tests/runeblade_fx_test.cpp; this one every literal."""
from __future__ import annotations

from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'src'
NUM = r'([0-9]*\.?[0-9]+)f'

shapes = (SRC / 'gpufx' / 'gpufx_shapes.h').read_text(encoding='utf-8')
most = float(re.search(r'inline constexpr float kRuneLineMost=' + NUM + ';', shapes).group(1))
default = float(re.search(r'float lineWidth=' + NUM + ';', shapes).group(1))
fx = (SRC / 'runeblade_fx_logic.h').read_text(encoding='utf-8')
ether = float(re.search(r'inline constexpr float kRuneLine=' + NUM + ';', fx).group(1))

bad: list[str] = []
seen = 0
for p in sorted(SRC.rglob('*')):
    if p.suffix not in ('.h', '.cpp', '.inc'):
        continue
    for n, line in enumerate(p.read_text(encoding='utf-8', errors='replace').splitlines(), 1):
        for m in re.finditer(r'\blineWidth\s*=\s*([^;,)]+)', line):
            v = m.group(1).strip()
            seen += 1
            num = re.fullmatch(NUM, v)
            if num is None:   # kRuneLine (checked below) or a helper's parameter (src/ultimate.cpp Rune: ultimate_runes.h's own)
                continue
            if num is not None and not 0.0 < float(num.group(1)) <= most:
                bad.append(f'{p.relative_to(ROOT)}:{n}: lineWidth={v} over kRuneLineMost {most}')

if not 0.0 < default <= most:
    bad.append(f'RuneDisc default lineWidth {default} over kRuneLineMost {most}')
if not 0.0 < ether <= most:
    bad.append(f'kRuneLine {ether} over kRuneLineMost {most}')
if seen < 5:
    bad.append(f'only {seen} lineWidth assignments found: the pattern no longer matches the sources')
for b in bad:
    print('FAIL', b)
print(f'rune_line_guard: {seen} lines checked, {len(bad)} failed')
sys.exit(1 if bad else 0)
