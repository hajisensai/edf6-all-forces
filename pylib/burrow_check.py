"""Assess ground safety in one already isolated Steel Tide mission log.

The caller checks install hashes, mute, run status, restoration and screenshots.
The game log alone can verify neither the configuration nor the final image.
"""
from __future__ import annotations

import math
import re

_STAMP = re.compile(r'^\[\d{2}:\d{2}:\d{2}\.\d{3}\]\s+')
_MAP = re.compile(r'STREAMWORLD live on ([^:\s]+)')
_BREACH = re.compile(r'ANT BURROW breach(?: surface=-?\d+ moved=\d+ at -?\d+\.\d+ -?\d+\.\d+ -?\d+\.\d+)?')
_CARRY = re.compile(r'MECHWORM carry actor=(player|vehicle) object=((?:0x)?[\da-fA-F]+)')
_PULSE = re.compile(r'MECHWORM swallow pulse=([1-5])(?: |$)')
_RELEASE = re.compile(
    r'MECHWORM release actor=(player|vehicle) same=([01]) alive=([01]) '
    r'at=\(([^,]+),([^,]+),([^)]+)\) measured=([01]) floor=(\S+)')
_UNDER = re.compile(r'UNDERGROUND (.+?) (\S+) went under the ground\b')
_POSITION = re.compile(r'\b(?:player|human)=\([^,\r\n]+,([^,\r\n]+),[^)\r\n]+\)')


def review(text: str, *, burrow: bool) -> dict:
    """burrow=True expects the isolated ant scene, False a natural-camera worm encounter."""
    issues, missing = [], []
    maps = []
    spawns = breaches = swallows = releases = live_releases = 0
    under = restores = restore_failures = deep = others = during_carry = 0
    actor = carried = None
    pulse = 0
    evidence = {}

    def point(kind, number):
        # Log offsets let the caller select the corresponding pictures without
        # copying lines containing object addresses into a public report.
        evidence.setdefault(kind, number)

    def problem(bucket, reason, number):
        if reason not in bucket:
            bucket.append(reason)
            point(reason, number)

    for n, raw in enumerate(text.lstrip('\ufeff').splitlines(), 1):
        line = _STAMP.sub('', raw, count=1)
        if m := _MAP.match(line):
            maps.append(m[1])
            if len(maps) > 1:
                problem(missing, 'multiple scene starts', n)
            continue
        if line.startswith(('COMBINED_ARMS REFUSED', 'ANT BURROW controller refused')):
            problem(missing, 'scene or controller refused', n)
        if not burrow and line.startswith('BENCHVIEW on '):
            problem(missing, 'fixed camera excludes swallowing', n)
        if _BREACH.fullmatch(line):
            if not maps:
                problem(missing, 'breach outside scene', n)
            breaches += 1
            point('breach', n)
        elif line.startswith('ANT BURROW breach'):
            problem(missing, 'malformed ant breach', n)
        if line.startswith('MECHWORM spawned'):
            if not maps:
                problem(missing, 'worm outside scene', n)
            spawns += 1
        if m := _CARRY.fullmatch(line):
            if actor or pulse:
                problem(missing, 'previous transit has no exit', n)
            if not spawns:
                problem(missing, 'intake before worm spawn', n)
            actor, carried = m[1], m[2].lower()
            pulse = 0
            point('intake', n)
        elif m := _PULSE.match(line):
            number = int(m[1])
            if number == 1:
                swallows += 1
                point('swallow', n)
            if not actor or number != pulse + 1:
                problem(missing, 'missing intake or out-of-order pulse', n)
            pulse = number
        elif line.startswith('MECHWORM carry failed'):
            problem(issues, 'worm movement failed', n)
            actor = carried = None
            pulse = 0
        elif line.startswith('MECHWORM carry cancelled'):
            problem(missing, 'rider changed or lost during transit', n)
            actor = carried = None
            pulse = 0
        elif line.startswith('MECHWORM release'):
            point('exit', n)
            result = _RELEASE.fullmatch(line)
            if not result or result[1] != actor or not pulse:
                problem(missing, 'release without a matching swallow', n)
            elif result[2] != '1':
                problem(missing, 'passenger identity lost at exit', n)
            else:
                try:
                    x, y, z, floor = (float(result[i]) for i in (4, 5, 6, 8))
                except ValueError:
                    problem(missing, 'invalid exit coordinates', n)
                else:
                    if not all(math.isfinite(v) for v in (x, y, z, floor)):
                        problem(missing, 'nonfinite exit coordinates', n)
                    elif y < -1000:
                        deep += 1
                        problem(issues, 'extremely low passenger at exit', n)
                    elif result[7] != '1':
                        problem(missing, 'exit floor unavailable', n)
                    elif y < floor:
                        problem(issues, 'passenger below ground after exit', n)
                    else:
                        # Lethal damage may be delivered immediately after placement.
                        # Its exit still counts, but cannot prove control was returned.
                        releases += 1
                        if result[3] == '1':
                            live_releases += 1
                            point('live_exit', n)
            actor = carried = None
            pulse = 0
        elif line.startswith(('MECHWORM carry ', 'MECHWORM swallow ')):
            problem(missing, 'malformed transit event', n)

        if m := _UNDER.match(line):
            if m[1] == 'player' or (actor == 'vehicle' and m[2].lower() == carried):
                under += 1
                during_carry += int(bool(actor))
                problem(issues, 'fall alarm during transit' if actor else 'player fall alarm', n)
            else:
                others += 1
        elif line.startswith('UNDERGROUND RECOVER '):
            # The two recovery writers cover only the player and their ridden
            # vehicle. Ambient cars have WatchUnder diagnostics but no recovery.
            failed = line.startswith('UNDERGROUND RECOVER FAILED ') or ' failed:' in line
            restores += int(not failed)
            restore_failures += int(failed)
            during_carry += int(bool(actor))
            problem(issues, 'recovery during transit' if actor else 'player or ridden vehicle recovery', n)
        elif actor and line.startswith('EXIT the player put down '):
            problem(issues, 'dismount correction during transit', n)

        for position in _POSITION.finditer(line):
            try:
                height = float(position[1])
            except ValueError:
                continue
            if not math.isfinite(height) or height < -1000:
                deep += 1
                problem(issues, 'invalid or extremely low player height', n)

    if maps != ['AF_STEELTIDE']:
        missing.append('expected one AF_STEELTIDE scene')
    if actor or pulse:
        missing.append('incomplete transit at end of scene')
    if burrow:
        if breaches < 10:
            missing.append('fewer than ten ant breaches')
    else:
        if spawns != 1:
            missing.append('expected one worm spawn')
        if not swallows:
            missing.append('no swallowed player')
        if not live_releases:
            missing.append('no live passenger observed above ground after release')
    problems = issues + missing
    return dict(verified=not problems, status='fail' if issues else 'inconclusive' if missing else 'pass',
                problems=problems, scene='ant' if burrow else 'worm', breaches=breaches, spawns=spawns,
                swallows=swallows, releases=releases, live_releases=live_releases, under=under, restores=restores,
                restore_failures=restore_failures, deep=deep, other_objects=others, during_carry=during_carry,
                evidence=evidence)
