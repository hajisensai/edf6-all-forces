"""Read back a local equipment build against the two installed games."""
from pathlib import Path
import argparse
import hashlib
import json

import _paths  # noqa: F401
import cas_legacy
import dsgo
import gamedir
import mab_legacy
import make_edf41_outfits
import mdb
import outfit41
import rabpool


def check(folder: Path):
    reg = json.loads((folder/'outfits.json').read_text(encoding='utf8'))
    game = gamedir.find_or_dev()
    stock = make_edf41_outfits.reader(game)
    original = make_edf41_outfits.reader(gamedir.find_other(gamedir.EDF41, near=game))
    if reg['skipped'] or {c['class'] for c in reg['classes']} != set(outfit41.SPECS):
        raise ValueError('expected all four classes')

    def read(rel):
        data = rabpool.unpack(rel, lambda p: (folder/'outfits'/p).read_bytes())
        if hashlib.sha256(data).hexdigest() != reg['files'][rel]:
            raise ValueError(rel)
        return data

    for row in reg['classes']:
        key = row['class']
        spec = outfit41.SPECS[key]
        read(row['menu'])
        src = dsgo.parse(stock(spec.base_sgo)).root.get('animation_model').items
        dst = dsgo.parse(read(row['battle'])).root.get('animation_model').items
        if outfit41.rel_of(dst[1]) != 'OBJECT/'+spec.out+'.CAS':
            raise ValueError(f'{key}: missing private CAS reference')
        before = cas_legacy.cas_layout(stock(outfit41.rel_of(src[1]))).canm
        after = cas_legacy.cas_layout(read(outfit41.rel_of(dst[1]))).canm
        if len(before.clips) != len(after.clips) or after.names[:len(before.names)] != before.names:
            raise ValueError(f'{key}: stock CAS indices changed')
        archive = read('OBJECT/'+spec.out+'.MRAB')
        rab = mdb.rab_read(archive)
        models = [f for f in rab.files if f.name.lower().endswith('.mdb')]
        if len(models) != 3 or outfit41.check_archive(archive, [f.name for f in models]):
            raise ValueError(f'{key}: invalid archive')
        names = set.intersection(*(set(outfit41.names(mdb.mdb_read(f.data))) for f in models))
        if row['report']['folded']:
            raise ValueError(f'{key}: equipment folded into parent bones')
        if key == 'wingdiver':
            if not {'e41_arc_l', 'e41_arc_r', 'booster_center', 'aux_arm_l', 'aux_arm_r',
                    'booster_wingTailT_l', 'booster_wingTailB_r'} <= names:
                raise ValueError('missing PaleWing energy or equipment anchors')
            # The emissive pair is drawn separately. Reject any extra mesh vertices,
            # including solid extensions of the short hair, at all three distances.
            old = outfit41.sgo.load(data=original(spec.edf41_sgo))
            archive41, body, lods = outfit41.model_entry(old['animation_model'][0])
            raw41 = mdb.rab_read(original(outfit41.rel_of(archive41)))
            for level, source in enumerate([body]+[f for f, _ in lods]):
                raw = outfit41._member(raw41, source).data
                model = mdb.mdb_read(outfit41.mdb_legacy.mdb_from_legacy(raw))
                expected = sum(mesh.nverts for obj in model.objects for mesh in obj.meshes)
                member = spec.out.lower()+('' if not level else f'-lod{level}')+'.mdb'
                actual = mdb.mdb_read(outfit41._member(rab, member).data)
                if sum(mesh.nverts for obj in actual.objects for mesh in obj.meshes) != expected:
                    raise ValueError(f'{member}: geometry differs from the source count')
        tally = {}
        for a, b in zip(before.clips, after.clips):
            if ((a.name, a.loop, a.frames, a.duration, a.step) != (b.name, b.loop, b.frames, b.duration, b.step)
                    or b.tracks[:len(a.tracks)] != a.tracks):
                raise ValueError(f'{key}: stock clip changed {a.name}')
            for bone, *indices in b.tracks[len(a.tracks):]:
                name = after.names[bone]
                if name not in names or any(i >= 0 and after.channels[i].count not in (1, b.frames) for i in indices):
                    raise ValueError(f'{key}: invalid timing or bone {name}')
                tally[name] = tally.get(name, 0)+1
        if not tally or tally != row['report']['equipment_tracks']:
            raise ValueError(f'{key}: track accounting')
        if mab_legacy.mab_events(src[2].data) != mab_legacy.mab_events(dst[2].data):
            raise ValueError(f'{key}: changed gameplay events')
        if key in ('wingdiver', 'fencer'):
            sgo = outfit41.sgo.load(data=original(spec.edf41_sgo))
            raw = bytes.fromhex(sgo['animation_model'][2][4:])
            locators = {l.name: l for group, l in mab_legacy.mab_locators(dst[2].data) if group == 0}
            matched = 0
            for group, loc in mab_legacy.mab_locators(raw):
                if group or not loc.name.startswith(('booster_l', 'booster_r', 'booster_core', 'streamer_', 'ブースター')):
                    continue
                if locators[loc.name] != loc or loc.node not in names:
                    raise ValueError(f'{key}: displaced locator {loc.name}')
                matched += 1
            if matched != (11 if key == 'wingdiver' else 4):
                raise ValueError(f'{key}: incomplete locator set')
        print(f'{key}: {len(models)} LODs, {len(after.clips)} clips, {sum(tally.values())} equipment tracks')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('folder', type=Path)
    check(parser.parse_args().folder)
