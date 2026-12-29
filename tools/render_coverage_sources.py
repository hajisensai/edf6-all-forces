'''List C++ rendering call sites for a manual coverage review.

These are source locations, not activity, completeness or frame counts. The
first-party command-list recorders and their submit sites are different stages.
A nearby counter or a linked owner is a review hint, never runtime evidence.
'''
from __future__ import annotations

import argparse
from collections import Counter
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'pylib'))
from srcscan import masked

# Member call arity excludes self. Drop UI labels and other high-level methods
# also named Draw(), but surface unknown argument shapes for review.
ARITY = {'Draw': 2, 'DrawIndexed': 3, 'DrawInstanced': 4, 'DrawIndexedInstanced': 5,
         'DrawAuto': 0, 'DrawIndexedInstancedIndirect': 2, 'DrawInstancedIndirect': 2,
         'Dispatch': 3, 'DispatchIndirect': 2, 'ExecuteIndirect': 6,
         'DispatchRays': 1, 'DispatchMesh': 3, 'ExecuteCommandList': 2, 'ExecuteCommandLists': 2}
CALL = re.compile(r'->\s*(' + '|'.join(ARITY) + r')\s*\(')
MARKER = re.compile(r'\bcoverage::(?:Count|geometry::(?:Original|FieldReference|MeshSubmitted|Submitted))\s*\(')
# Some calls have a single owner outside the command recorder. Keep an explicit
# index here to make missing owner markers and new, unreviewed code visible.
OWNERS = {
    'foliage_render.h': ['foliage_native.inc'],
    'foliage_native.inc': ['foliage_native.inc'],
    'gpufx_ao12.cpp': ['gpufx_ao12_game.cpp'],
    'gpufx_compute12.cpp': ['gpufx_compute12.cpp'],
    'gpufx_cluster12.cpp': ['gpufx_cluster12_game.cpp'],
    'gpufx_decal12.cpp': ['gpufx_decal12_game.cpp'],
    'gpufx_instance12.cpp': ['gpufx_instance12.cpp', 'gpufx_extra_instances12_game.cpp'],
    'gpufx_extra_instances12_game.cpp': ['gpufx_instance12.cpp', 'gpufx_extra_instances12_game.cpp'],
    'gpufx_extra_instances12_effect.inc': ['gpufx_extra_instances12_effect.inc'],
    'gpufx_atmosphere12.inc': ['gpufx_atmosphere12.inc'],
    'gpufx_leaf12.cpp': ['gpufx_leaf12_game.cpp'],
    'gpufx_layer12.cpp': ['gpufx_layer12_game.cpp'],
    'gpufx_sky12.cpp': ['gpufx_sky12_game.cpp'],
    'gpufx_lighting12.cpp': ['gpufx_lighting12_game.cpp'],
    'gpufx_post12.cpp': ['gpufx_post12_game.cpp'],
    'gpufx_plant12.cpp': ['gpufx_plant12_game.cpp'],
    'gpufx_marks12_native.inc': ['gpufx_marks12_game.cpp'],
    'gpufx_ui12.cpp': ['gpufx_ui12_game.cpp', 'gpufx_fxaa12_game.cpp'],
    'gpufx_ui12_mask_check.inc': ['gpufx_ui12_game.cpp'],
    'gpufx_ui12_ms.inc': ['gpufx_ui12_ms_game.inc'],
    'gpufx_ui12_hud.inc': ['gpufx_ui12_hud_game.inc'],
    'gpufx_ui12_hud_plan.inc': ['gpufx_ui12_hud_game.inc'],
    'gpufx_ui12_trails.inc': ['gpufx_ui12_trails_game.inc'],
    'gpufx_ui12_trails_decode.inc': ['gpufx_ui12_trails_game.inc'],
    'gpufx_ui12_hud_check.inc': ['gpufx_ui12_hud_game.inc'],
    'gpufx_field_color12_batch.inc': ['gpufx_field_color12_batch.inc'],
    'gpufx_field_color12_native.cpp': ['gpufx_field_color12_native.cpp'],
    'gpufx_field12.cpp': ['gpufx_field12.cpp'],
    'gpufx_mesh12.cpp': ['gpufx_mesh12.cpp'],
    'gpufx_cloud12.cpp': ['gpufx_cloud12.cpp'],
    'gpufx_rays.cpp': ['gpufx_rays.cpp'],
}


def arguments(text, offset):
    depth, commas = 0, 0
    for i in range(offset, len(text)):
        char = text[i]
        if not depth and char == ')':
            return (commas + 1 if text[offset:i].strip() else 0), i
        if char in '([{':
            depth += 1
        elif char in ')]}':
            depth -= 1
        elif not depth and char == ',':
            commas += 1
    return None, offset


def inspect(path, source):
    text = masked(source)
    owners = OWNERS.get(path.name, [])
    markers = []
    for owner in owners:
        other = path.with_name(owner)
        target = text if other == path else masked(other.read_text(encoding='utf-8-sig')) if other.is_file() else ''
        uses_alias = re.search(r'\busing\s+coverage::Count\s*;', target) and re.search(r'\bCount\s*\(', target)
        if path.name == 'gpufx_cluster12.cpp' and 'controlOriginal' in text:
            # The empty-light counterexample submits a second independent
            # record and dispatches its own reference on a private target.
            # Require both paths before linking this file in the inventory.
            if not all(re.search(rf'\b{field}\b[^;]*\b{kind}\b', target)
                       for field, kind in [('controlOriginal', 'Proof11'), ('controlExecuted', 'Proof12')]):
                continue
        if MARKER.search(target) or uses_alias:
            markers.append(owner)
    for hit in CALL.finditer(text):
        op = hit[1]
        argc, end = arguments(text, hit.end())
        line = text.count('\n', 0, hit.start()) + 1
        # Stop at a second graphics API, even on the same line. A marker
        # after a second call cannot establish which branch was counted.
        # Some publishers update their local status flag immediately
        # after the API returns and before reporting the operation.
        after = '\n'.join(text[end:].split('\n', 3)[:3])
        next_call = CALL.search(after)
        if next_call:
            after = after[:next_call.start()]
        direct = bool(MARKER.search(after))
        receiver = re.search(r'(\w+)\s*$', text[:hit.start()])
        receiver = receiver[1] if receiver else '?'
        if argc is None:
            hint = 'review'
        elif argc != ARITY[op]:
            hint = 'other-arity'
        elif path.name == 'render_coverage.cpp':
            hint = 'forwarder'
        elif op == 'ExecuteCommandLists':
            hint = 'queue'
        elif receiver == 'list' or (path.name, receiver) in {
                ('gpufx_instance12.cpp', 'cmd'), ('gpufx_extra_instances12_effect.inc', 'cmd'),
                ('gpufx_plant12.cpp', 'l')}:
            hint = 'record'
        else:
            hint = 'candidate'
        yield dict(file=path.as_posix(), line=line, method=op, receiver=receiver,
                   stage=hint, nearby=direct, linked=markers)


def inventory(root=ROOT):
    for path in sorted((root / 'src').rglob('*')):
        if path.suffix.lower() not in ('.h', '.hpp', '.cc', '.cpp', '.inc'):
            continue
        source = path.read_text(encoding='utf-8-sig')
        if not CALL.search(source):
            continue
        for row in inspect(path, source):
            row['file'] = path.relative_to(root).as_posix()
            yield row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--json', type=Path)
    parser.add_argument('--all', action='store_true', help='Print calls with review hints and name collisions too')
    args = parser.parse_args()
    rows = list(inventory())
    if args.json:
        args.json.write_text(json.dumps(rows, indent=2) + '\n', encoding='utf-8')
    print('C++ lexical inventory. No runtime counts inferred.')
    print('Source locations by stage:', dict(Counter(row['stage'] for row in rows)))
    for row in rows:
        if not args.all and (row['stage'] in ('other-arity', 'forwarder', 'queue') or
                             row['nearby'] or row['linked']):
            continue
        owner = ','.join(row['linked']) or '-'
        print(f"{row['file']}:{row['line']} {row['receiver']}->{row['method']} "
              f"stage={row['stage']} adjacent={int(row['nearby'])} owner={owner}")


if __name__ == '__main__':
    main()
