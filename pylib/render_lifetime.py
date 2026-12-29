"""Separate scene-local rendering receipts from process-wide installation.

A new preload closes every scene, even for A -> B -> A. Within one
preload each generation of a SessionOwner has its own proof and counters.
Never replace a missing or invalid scene with the last successful one.
"""
from __future__ import annotations

import re

_MAP = re.compile(r'\bSTREAMWORLD map ([\w-]+):')
_RESET = re.compile(r'\bMISSION phase resets \(')
_GEN = re.compile(r'\bgeneration=(\S+)')
_INSTALL = re.compile(r'^installed=')


def by_scope(text, tag, validate):
    """Run a check for one native hook, retaining real line numbers.

    The validator accepts pairs (line number, raw line). Only the original
    install may be carried across scopes. A summary, proof or diagnostic
    never migrates. A generation switch without a new scene can also occur
    on a device reset, so it must independently satisfy the full validator.
    """
    match = re.compile(r'\b' + re.escape(tag) + r'\b *(.*)$')
    boundary = _MAP if _MAP.search(text) else _RESET
    records = []
    previous = 0
    generation = 0
    start = 1
    index = -1
    name = None
    installs, rows, ordering = [], [], []

    def finish():
        nonlocal previous
        entry = validate([*installs, *rows])
        issues = [*ordering, *entry['problems']]
        valid = bool(rows) and entry['verified'] and not issues
        state = 'unobserved' if not rows else 'verified' if valid else 'failed'
        entry.update(index=max(0, index), map=name, start_line=start, epoch=generation,
                     state=state, verified=valid, problems=issues)
        records.append(entry)
        previous = max(previous, generation)
        rows.clear()
        ordering.clear()

    for number, line in enumerate(text.splitlines(), 1):
        marker = boundary.search(line)
        if marker:
            if index >= 0 or rows:
                if index < 0:
                    ordering.append(f'{tag} work outside a measured map')
                finish()
            index += 1
            name = marker[1] if boundary is _MAP else None
            start = number
            generation = 0
            continue
        found = match.search(line)
        if not found:
            continue
        body = found[1]
        if _INSTALL.match(body):
            if rows or records or installs:
                ordering.append(f'{tag} line {number} duplicate or late install')
            installs.append((number, line))
            continue
        hits = _GEN.findall(body)
        if hits:
            if (len(hits) != 1 or not re.fullmatch(r'[1-9]\d{0,19}', hits[0])
                    or int(hits[0]) >= 1 << 64):
                ordering.append(f'{tag} line {number} invalid generation')
            else:
                current = int(hits[0])
                if generation and current != generation:
                    finish()
                    start = number
                if current <= previous:
                    ordering.append(f'{tag} line {number} reused or regressing generation')
                generation = current
        rows.append((number, line))
    finish()
    return records


def checked(records):
    """Report all faults. Flat fields, when present, describe only the last scope."""
    problems = []
    for record in records:
        where = f"{record['map'] or 'session'}[{record['index']}]"
        problems.extend((where + ' ' if len(records) > 1 else '') + p for p in record['problems'])
    result = dict(records[-1])
    if len(records) > 1:
        result['scopes'] = records
        if any(not r['verified'] for r in records):
            result['state'] = 'failed' if any(r['state']=='failed' for r in records) else 'unobserved'
    result.update(verified=all(r['verified'] for r in records), problems=problems)
    return result


def by_mission(text, validate, *, install, activity, generations=None):
    """Split checks with several coupled hooks at a real preload.

    Installations belong to the process. Preserve printed line offsets and
    never pass a previous scene's surfaces, counters or proof to the next.
    For two profiles sharing one renderer, require publication of both
    in a scene to claim coverage of both there.
    """
    boundary = _MAP if _MAP.search(text) else _RESET
    lines = text.splitlines()
    boundaries = [(index, m[1] if boundary is _MAP else None)
                  for index, line in enumerate(lines) if (m := boundary.search(line))]
    if len(boundaries) < 2:
        return validate(text)
    shared = re.compile(install)
    events = re.compile(activity)
    identity = re.compile(generations) if generations else None
    epoch = {}
    first = boundaries[0][0]
    prefix = ''.join((line if shared.search(line) else '')+'\n' for line in lines[:first])
    scopes = []
    for index,(begin, name) in enumerate(boundaries):
        end = boundaries[index+1][0] if index+1 < len(boundaries) else len(lines)
        section = lines[begin:end]
        # Include all startup diagnostics in the first check.
        part = (prefix + '\n'*(begin-first) + '\n'.join(section) if index else '\n'.join(lines[:end]))
        data = validate(part)
        observed = False
        if not index and any(events.search(line) for line in lines[:begin]):
            data['problems'].append('draw before first map')
        seen = {}
        for i,line in enumerate(section,begin+1):
            if events.search(line):
                observed = True
            if identity and (entry := identity.search(line)):
                tag, value = entry[1], int(entry[2])
                if value <= epoch.get(tag,0) or value < seen.get(tag,0):
                    data['problems'].append(f'{tag} line {i} reused or regressing generation')
                seen[tag] = value
        epoch.update(seen)
        if not observed and not data['problems']:
            data['problems'].append('requested pass unobserved')
        valid = observed and data['verified'] and not data['problems']
        data.update(index=index, map=name, start_line=begin+1, verified=valid,
                    state='unobserved' if not observed else 'verified' if valid else 'failed')
        scopes.append(data)
    result = checked(scopes)
    if 'complete' in result:
        result['complete'] = result['verified'] and all(r['complete'] for r in scopes)
    return result
