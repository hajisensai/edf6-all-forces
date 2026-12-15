"""The streamed props' tick (src/streamworld_props.cpp StreamWorldPropsTick) leaves no frame of nothing where a single
should stand, and counts what the frame's draw shows (docs/streamworld-props.md §3.6, §9 `SWPTEST near`):

- the near singles not placed are counted after AttachStep, not in Wants: a prefetched block published this tick is
  attached in it (`SWPROP ready ... ticks=0`), so a count before the attach called its singles missing for a frame the
  draw had them in (the 1-frame, 1-building `missing_frames` of every lap at the same block swaps);
- a fallen single the stock let go is replaced by its ruin in the same tick (Succeed: retired, laid out, its Preload
  made and attached), every tick (FallStep before Wants), not taken down to wait for an expiry, a worker batch and an
  attach in later ticks (the frames between `SWPROP let go` and `SWPROP replay`).

Source only, no game."""
from __future__ import annotations

import os
import re
import sys
import srcscan  # noqa: E402  (the one C++ reader: comments, literals, bodies, calls)

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
src = open(os.path.join(ROOT, 'src', 'streamworld_props.cpp'), encoding='utf-8').read()
checks = 0


def check(ok: object, why: str) -> None:
    global checks
    checks += 1
    if not ok:
        print('FAIL', why)
        sys.exit(1)


tick = srcscan.function(src, 'StreamWorldPropsTick')
wants = srcscan.function(src, 'Wants')
check(tick and wants, 'StreamWorldPropsTick and Wants found')

# --- the near count: after the frame's attaches ---
check(not srcscan.mentions(wants, 'nearMissing'), 'Wants counts the near singles missing: before the attach (a frame the draw has them)')
count = srcscan.function(src, 'CountNearMissing')
check(count and re.search(r'\+\+\s*nearMissing', srcscan.masked(count)), 'CountNearMissing counts nearMissing')
check(srcscan.calls(count, 'NearMissing'), 'CountNearMissing asks sp::NearMissing (the one rule, checked offline)')
check(srcscan.order(tick, 'AttachStep', 'CountNearMissing'), 'the near count runs after AttachStep in the tick')
mask = srcscan.masked(tick)
count_at = re.search(r'\bCountNearMissing\s*\(', mask).start()
sum_at = mask.find('++sumNearMissFrames')
check(sum_at > count_at, 'the summary\'s missing frames taken from the count after the attaches')
check(len(re.findall(r'\+\+\s*nearMissing', srcscan.masked(src))) == 1, 'nearMissing counted in one place only')

# --- a fallen single: its ruin in the same tick ---
succeed = srcscan.function(src, 'Succeed')
check(succeed, 'Succeed found (a let-go fallen single replaced)')
check(srcscan.order(succeed, 'FreeItem', 'LayOut', 'MakePreload', 'Attach'),
      'Succeed: the old pair retired, laid out, its Preload made, attached, in that order')
check(not srcscan.calls(succeed, 'TakeDown'), 'Succeed takes nothing down (its object is gone already)')
fall = srcscan.function(src, 'FallStep')
check(fall and srcscan.calls(fall, 'Succeed') and srcscan.mentions(fall, 'fell') and srcscan.calls(fall, 'Alive'),
      'FallStep replaces the fallen singles whose object went')
check(srcscan.order(tick, 'FallStep', 'Wants'), 'FallStep runs every tick before Wants')
watch = srcscan.function(src, 'WatchStep')
check(watch, 'WatchStep found')
# WatchStep's let-go branch: a fallen one replaced, never taken down to wait for the expiry, a batch and an attach.
branch = srcscan.masked(watch)
fell_at = re.search(r'if\s*\(\s*it\.fell\s*\)\s*\{\s*Succeed\s*\(', branch)
check(fell_at, 'WatchStep hands a fallen let-go single to Succeed')
check(fell_at and branch.find('TakeDown(') > fell_at.start(), 'WatchStep takes down only the unexplained let-go (fell=0)')

print(f'OK {checks} checks')
