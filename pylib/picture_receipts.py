"""Check the selected recording mode over the actual CPU sample, without scoring frame times.

Modes are logged on changes only. Use the full launch log, not each split
log: a second B in ABBA need not have a new record. An installed hook
alone is not a request to run every supported feature.
"""
from __future__ import annotations

import re
import time

# Order matches picture::Modes::Bits, including modes not currently implemented.
_SWITCHES = ('splitrecord', 'snapshotposes', 'snapshotcamera', 'snapshotrounds', 'snapshoteffects',
             'uilayer', 'splitring', 'splitapp', 'picturethread')
_LABELS = ('record', 'poses', 'camera', 'rounds', 'effects', 'ui', 'ring', 'app', 'thread')
_KEYS = frozenset((*_SWITCHES, 'picturesplit', 'snapshotprobe'))
_STAMP = re.compile(r'^\[(?:\d{4}-\d\d-\d\d )?(\d\d):(\d\d):(\d\d\.\d{3})\]\s+')
_PICTURE = ('PICTURE installed', 'PICTURE modes', 'PICTURE unavailable', 'PICTURE refused',
            'PICTURE stuck', 'PICTURE shadow fault', 'PICTURE original view=')
_PROBE = ('SNAPSHOT measurement installed', 'SNAPSHOT refused')


def _settings(values):
    return {k.strip().lower(): v.strip() for item in values or () for k, _, v in (item.partition('='),)
            if k.strip().lower() in _KEYS}


def requested(values):
    return bool(_settings(values))


def _required(mask):
    """The closure of one request, not a prefix of the level table."""
    if mask & 256:
        mask |= 128
    if mask & 128:
        mask |= 127
    if mask & 24:
        mask |= 4
    if mask & 4:
        mask |= 2
    if mask & (2 | 32 | 64):
        mask |= 1
    return mask


def profiles(common, changes, installed=None):
    """Last settings win. Each leg overlays the original launch, not the prior leg.
    Watch both halves when a key was set only on B. Do not infer an
    experiment from a user's installed ini on an unrelated run.
    """
    base = _settings(common)
    edits = [_settings(row) for row in changes]
    touched = set(base).union(*edits)
    if not touched:
        return []
    if installed:
        import support_config
        ini = installed.decode('utf-8-sig')
        existing = {k: value for k in _KEYS if (value := support_config.get(ini, k))}
        base = {**existing, **base}
    result = []
    for edit in edits:
        actual = {**base, **edit}
        cfg = {}
        for k, v in actual.items():
            raw = v.partition(';')[0].strip()
            try:
                cfg[k] = int(raw, 10)
            except ValueError:
                cfg[k] = -1
        scope = {}
        if touched - {'snapshotprobe'}:
            mask = sum((1 << i) for i, k in enumerate(_SWITCHES) if cfg.get(k))
            scope.update(requested=mask, required=_required(mask), setup=cfg.get('picturesplit'))
        if 'snapshotprobe' in touched:
            scope['probe'] = cfg.get('snapshotprobe', 0)
        if any(cfg.get(k, 0) not in range(4 if k == 'snapshotprobe' else 2) for k in touched):
            scope['invalid'] = 'picture mode: invalid switch value'
        result.append(scope)
    return result


def _mode(body):
    flags = {}
    for item in body.split()[2:]:
        key, _, value = item.partition('=')
        if key in _LABELS:
            if value not in ('0', '1') or key in flags:
                return None
            flags[key] = int(value)
    if len(flags) == len(_LABELS):
        return sum(flags[k] << i for i, k in enumerate(_LABELS))
    return None


def _anchor(run, start):
    """Preserve the capture machine's local clock for later offline review."""
    known = (run.get('picture') or {}).get('anchor')
    if known is not None:
        return known
    lt = time.localtime(start)
    return start, run.get('start_tod', lt.tm_hour*3600 + lt.tm_min*60 + lt.tm_sec + start % 1)


class Timeline:
    def __init__(self, lines):
        self.entries = []
        for row in lines:
            if 'PICTURE ' not in row and 'SNAPSHOT ' not in row:
                continue
            stamp = _STAMP.match(row)
            body = (row[stamp.end():] if stamp else row).strip()
            if not body.startswith((*_PICTURE, *_PROBE)):
                continue
            when = None
            if stamp:
                hh, mm, ss = map(float, stamp.groups())
                if hh < 24 and mm < 60 and ss < 60:
                    when = hh * 3600 + mm * 60 + ss
            self.entries.append((when, body))

    @classmethod
    def read(cls, log):
        try:
            with open(log, encoding='utf-8', errors='replace') as f:
                return cls(f)
        except FileNotFoundError:
            return cls(())

    def attach(self, wanted, run, *, field='error', anchor=None):
        if not wanted or not (run.get('windows') or {}).get('cpu'):
            return None
        if anchor is None:
            anchor = _anchor(run, run['windows']['cpu'][0])
        why = self.check(wanted, run, anchor)
        run['picture'] = dict(request=wanted, verified=not why, problem=why, anchor=anchor)
        if why:
            run.setdefault(field, why)
        return why

    def check(self, wanted, run, anchor=None):
        """Return the reason for an unusable run or None. Scope each leg
        separately. Persistent mode changes in pauses still affect the next
        clean span; temporary changes outside all clean spans do not.
        """
        if wanted.get('invalid'):
            return wanted['invalid']
        windows = run.get('windows') or {}
        spans = windows.get('spans', [windows['cpu']] if 'cpu' in windows else [])
        if not spans or any(lo >= hi for lo, hi in spans):
            return 'picture mode: no clean sample'
        if anchor is None:
            anchor = _anchor(run, windows.get('cpu', spans[0])[0])
        for lo, hi in spans:
            if why := self._span(wanted, lo, hi, anchor):
                return 'picture mode: ' + why
        return None

    def _span(self, wanted, begin, end, anchor):
        origin, clock = anchor
        required = wanted.get('required')
        needs_hook = required or wanted.get('setup')
        capable = None
        active = probe = 0
        failure = unavailable = None
        rejected = False
        entered = False

        def mismatch():
            if failure:
                return failure
            if 'probe' in wanted and probe != wanted['probe']:
                return f"expected SnapshotProbe={wanted['probe']}, installed {probe}"
            if required is None:
                return None
            if rejected:
                return unavailable
            if needs_hook and not capable:
                return unavailable or 'PICTURE installed receipt missing'
            if wanted.get('setup') == 0 and capable is not None:
                return 'PictureSplit=0 but the hook was installed'
            if required and required & ~capable:
                return unavailable or f'capable {capable:03X} lacks required {required:03X}'
            if active is None or active != required:
                actual = 'unknown' if active is None else f'{active:03X}'
                return unavailable or f'expected {required:03X}, active {actual}'

        for t, body in self.entries:
            if ((body.startswith(_PICTURE) and required is None) or
                    (body.startswith(_PROBE) and 'probe' not in wanted)):
                continue
            if t is None:
                return 'missing or malformed mode timestamp'
            at = origin + ((t-clock+43200) % 86400 - 43200)
            if at >= end:
                continue
            if at > begin and not entered:
                entered = True
                if why := mismatch():
                    return why
            if body.startswith('PICTURE installed'):
                match = re.fullmatch(r'PICTURE installed capable=([0-9A-Fa-f]{3})', body)
                if not match or capable is not None:
                    return 'invalid or duplicate installation receipt'
                capable = int(match[1], 16)
            elif body.startswith('PICTURE modes'):
                active = _mode(body)
                unavailable = None
                rejected = False
            elif body.startswith('PICTURE unavailable'):
                if at >= begin:
                    return body
                unavailable = body
                # A failed request can leave the last successful latch
                # unchanged. Do not carry that rejection into a subsequent
                # request for exactly the still-active subset.
                actual = re.search(r'\bactive=([0-9A-Fa-f]{3})\b', body)
                asked = re.search(r'\brequested=([0-9A-Fa-f]{3})\b', body)
                rejected = (not actual or int(actual[1], 16) != required or
                            not asked or int(asked[1], 16) == wanted['requested'])
            elif body.startswith('PICTURE original view='):
                if required and at >= begin:
                    return body
            elif body.startswith('SNAPSHOT measurement installed'):
                match = re.search(r'\bSnapshotProbe=(\d+)\b', body)
                if not match:
                    return 'invalid snapshot installation receipt'
                probe = int(match[1])
            elif needs_hook or wanted.get('probe'):
                failure = body
            if entered and (why := mismatch()):
                return why
        return mismatch()
