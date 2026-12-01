"""tools/make_dolls.py / pylib/doll_model.py: the doll drone's new dolls, built from the model pack on the stock Ayame
decoy, read back.

Offline against src/ (always): the dolls, their SGO paths and voice counts are the plugin's (src/doll_logic.h), the voice
folder its (src/jetaudio.cpp `<dll name>_doll\\<doll>_<i>.wav`, the installer's PLUGIN), the generator registered with
the installer, the build cache, the ledger and the release.
With Root.cpk and the model folders (skipped without, as on CI): every file built and read back, each archive's
skeleton Ayame's, every vertex 100 % on koshi, every material and texture in place, every SGO without voice / answer
and on Ayame's CAS / EFARC / SHKT, the looks at the brief's heights; install / remove through the ledger in a scratch
game folder.
"""
from __future__ import annotations

import os
import re
import shutil
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

import buildcache  # noqa: E402
import doll_model as dm  # noqa: E402
import ledger  # noqa: E402
import make_dolls  # noqa: E402


def src(rel: str) -> str:
    return (ROOT / rel).read_text(encoding='utf-8')


class PluginContractTests(unittest.TestCase):
    def test_dolls_and_voices_are_the_plugins(self) -> None:
        logic = src('src/doll_logic.h')
        voices = dict(re.findall(r'X\((\w+),(\d+)\)', re.search(r'#define CREW_DOLL_VOICES\(X\)(.*)', logic).group(1)))
        self.assertEqual({k: int(v) for k, v in voices.items()}, dm.VOICES)
        self.assertEqual(set(dm.DOLLS), set(dm.VOICES))
        paths = set(re.findall(r'L"(app:/object/edf6vc_doll_[a-z0-9_]+\.sgo)"', logic))
        self.assertEqual(paths, {dm.sgo_path(n) for n in dm.names()})
        self.assertEqual({p.rsplit('/', 1)[1].upper() for p in paths}, {dm.sgo_file(n) for n in dm.names()})

    def test_voice_folder_is_the_plugins(self) -> None:
        import installer
        self.assertEqual(make_dolls.VOICE_DIR, f'Plugins/{installer.PLUGIN}_doll')
        self.assertIn(r'L"_doll\\%ls_%d.wav"', src('src/jetaudio.cpp'))
        self.assertNotEqual(make_dolls.VOICE_DIR.split('/')[1], installer.WT_DIR)
        self.assertEqual(sorted(r for r in make_dolls.names() if r.endswith('.wav')),
                         sorted(f'Plugins/{installer.PLUGIN}_doll/{d}_{i}.wav'
                                for d, n in dm.VOICES.items() for i in range(1, n + 1)))

    def test_registered_with_the_install(self) -> None:
        self.assertIn(make_dolls.OWNER, ledger.OWNERS)
        self.assertIn('dolls', buildcache.GROUPS)
        self.assertEqual(buildcache.generator('dolls'), 'make_dolls')
        self.assertEqual(buildcache.MODEL_INPUTS['dolls'], tuple(f'doll_{d}' for d in dm.DOLLS))
        installer = src('tools/installer.py')
        for needle in ('make_dolls.install(game, dolls)', 'make_dolls.remove', "('dolls', dolls)"):
            self.assertIn(needle, installer)
        release = src('tools/build_release.py')
        for needle in ("'make_dolls'", "'doll_model'", "'doll_nailong'", "'doll_tomori'"):
            self.assertIn(needle, release)

    def test_each_model_folder_is_its_own_cache_input(self) -> None:
        with tempfile.TemporaryDirectory() as game:
            Path(game, 'Root.cpk').write_bytes(b'')
            got = buildcache.inputs(game, 'dolls')
        self.assertTrue({f'model:doll_{d}' for d in dm.DOLLS} <= set(got), sorted(got))
        self.assertNotIn('model', got)


class BuiltDollTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        import rootcpk
        if not (Path(rootcpk.DEFAULT_GAME) / 'Root.cpk').is_file():
            raise unittest.SkipTest('EDF6 Root.cpk unavailable')
        missing = [d for d in dm.DOLLS if dm.model_dir(d) is None]
        if missing:
            raise unittest.SkipTest(f'model folders missing: {missing}')
        import vcobjects as vc
        cls.game = vc.Game(rootcpk.DEFAULT_GAME)
        cls.base = dm.stock(cls.game)
        cls.files = make_dolls.build(rootcpk.DEFAULT_GAME)

    def test_every_file_is_built(self) -> None:
        self.assertEqual(set(self.files), set(make_dolls.names()))

    def test_ayame_is_what_the_brief_measured(self) -> None:
        # H: Ayame's model height as stock, her SGO's box top agreeing (a chibi on a stand, 3.76 m)
        import dsgo
        box = dsgo.to_py(dsgo.parse(self.base.sgo).root)['animation_model'][3]
        self.assertAlmostEqual(self.base.height, box[2][1], delta=0.01)

    def test_archives_and_sgos_read_back(self) -> None:
        import graft_pure as g
        from mdb import bone_named, mdb_read, rab_read
        for doll in dm.DOLLS:
            report = dm.check(self.game, self.base, doll, {r: b for r, b in self.files.items() if r.startswith('OBJECT/')
                                                            and any(r == f'OBJECT/{f(dm.name(doll, look))}'
                                                                    for look in dm.DOLLS[doll]
                                                                    for f in (dm.archive, dm.sgo_file))})
            for n, r in report.items():
                with self.subTest(doll=n):
                    rab = rab_read(self.files[f'OBJECT/{dm.archive(n)}'])
                    md = mdb_read(next(f for f in rab.files if f.name == dm.mdb_member(n)).data)
                    self.assertEqual(len(md.bones), dm.STOCK_BONES)
                    koshi = bone_named(md, dm.SKIN_BONE)
                    for me in md.objects[0].meshes:
                        bi, bw = g.skin_columns(me)
                        self.assertTrue(all(int(i[0]) == koshi and abs(w[0] - 1.0) < 1e-3 for i, w in zip(bi, bw)))
                    mats = {md.name_of(m.name) for m in md.materials}
                    self.assertTrue({dm.BODY, 'face', 'ayame_body'} <= mats)
                    members = {f.name.lower() for f in rab.files}
                    for t in md.textures:
                        self.assertIn(t.filename.lower(), members)
                    self.assertGreater(r['vertices'], 1000)
                    self.check_sgo(n)

    def check_sgo(self, n: str) -> None:
        import dsgo
        doc = dsgo.parse(self.files[f'OBJECT/{dm.sgo_file(n)}'])
        v = dsgo.to_py(doc.root)
        self.assertEqual(v['animation_model'][1], dm.STOCK_PATHS[0])
        self.assertEqual(v['animation_model'][5]['path'], dm.STOCK_PATHS[1])
        self.assertEqual(v['ragdoll'][0], dm.STOCK_PATHS[2])
        table = v['DecoySettings']['animation_table']
        stock = dsgo.to_py(dsgo.parse(self.base.sgo).root)['DecoySettings']['animation_table']
        for group, entries in table.items():
            self.assertEqual([e['animation'] for e in entries], [e['animation'] for e in stock[group]])
            for e in entries:
                self.assertFalse({'voice', 'answer'} & set(e), e)
                self.assertIn('material_animation', e)

    def test_heights(self) -> None:
        import numpy as np
        import graft_pure as g
        from mdb import mdb_read, rab_read
        H = self.base.height
        for doll, share in dm.HEIGHT_SHARE.items():
            tops = []
            for look in dm.DOLLS[doll]:
                n = dm.name(doll, look)
                rab = rab_read(self.files[f'OBJECT/{dm.archive(n)}'])
                md = mdb_read(next(f for f in rab.files if f.name == dm.mdb_member(n)).data)
                ys = np.concatenate([np.array(g.mesh_positions(me))[:, 1] for me in md.objects[0].meshes])
                tops.append(float(ys.max() - ys.min()))
            self.assertAlmostEqual(max(tops), share * H, delta=0.01, msg=doll)

    def test_install_and_remove_through_the_ledger(self) -> None:
        game = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, game, True)
        os.makedirs(os.path.join(game, 'Mods'))
        paths = make_dolls.install(game, self.files)
        self.assertEqual(len(paths), len(self.files))
        voice = os.path.join(game, 'Mods', *make_dolls.VOICE_DIR.split('/'))
        self.assertTrue(os.path.isfile(os.path.join(voice, 'nailong_1.wav')))
        deleted, kept = make_dolls.remove(game)
        self.assertEqual((len(deleted), kept), (len(self.files), []))
        self.assertFalse(os.path.exists(voice))


if __name__ == '__main__':
    unittest.main()
