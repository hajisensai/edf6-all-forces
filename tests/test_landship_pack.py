"""The land battleship pack: old builds are refused by name, and the measured header agrees with itself."""
import contextlib
import hashlib
import io
import json
import re
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

import allforces_launch
import land_battleship_mission as mission
import landship_collision
import landship_revision
import numpy as np

HEADER = Path(__file__).resolve().parents[1] / 'native/landship_layout.h'


def pack(folder: Path, revision) -> None:
    files = {path: path.encode() for path in mission.WITH_FLEET}
    record = json.loads(mission.manifest(files))
    record.pop('revision') if revision is None else record.update(revision=revision)
    files[mission.MANIFEST] = (json.dumps(record, indent=2) + '\n').encode()
    for path, data in files.items():
        (folder / path).parent.mkdir(parents=True, exist_ok=True)
        (folder / path).write_bytes(data)


class LandshipPackTest(unittest.TestCase):
    def test_only_installer_repair_can_defer_a_missing_companion(self):
        with TemporaryDirectory() as folder:
            mods = Path(folder) / 'Mods'
            pack(mods, landship_revision.REVISION)
            plugin = mods / mission.PLUGIN
            plugin.unlink()
            with self.assertRaisesRegex(ValueError, 'installation damaged'):
                mission.row(folder)
            self.assertIsNone(mission.row(folder, repair_missing=True))
            plugin.write_bytes(b'changed by the player')
            with self.assertRaisesRegex(ValueError, 'installation damaged'):
                mission.row(folder, repair_missing=True)

    def test_old_pack_is_refused_everywhere(self) -> None:
        # The pack of 2026-12-13 had no revision. The main installer updated the plugins round it.
        for revision in (None, landship_revision.REVISION - 1):
            with TemporaryDirectory() as folder:
                root = Path(folder)
                pack(root / 'Mods', revision)
                with self.assertRaisesRegex(landship_revision.StalePack, r'build <land-battleship\.glb> --ac8 .* install'):
                    mission.read_bundle(root / 'Mods')
                said = io.StringIO()
                with contextlib.redirect_stdout(said):
                    self.assertIsNone(mission.row(folder))
                self.assertIn('NOT MOUNTED', said.getvalue())
                self.assertIn(landship_revision.REBUILD, said.getvalue())
                started = []
                with patch.object(allforces_launch, 'is_installed', return_value=True), \
                        patch.object(allforces_launch, '_install_root', return_value=str(root / 'Mods')), \
                        patch.object(allforces_launch, 'mounted') as mounted, \
                        self.assertRaisesRegex(RuntimeError, 'make_land_battleship.py build'):
                    allforces_launch.launch_and_wait(folder, start_fn=lambda: started.append(1), running_fn=lambda: False,
                                                     shipped={})
                self.assertFalse(started or mounted.called)

    def test_current_pack_is_accepted(self) -> None:
        with TemporaryDirectory() as folder:
            pack(Path(folder) / 'Mods', landship_revision.REVISION)
            self.assertEqual(mission.row(folder)['key'], mission.KEY)
            mission.require_current(Path(folder) / 'Mods')
            mission.require_current(Path(folder))  # none installed

    def test_battle_files_of_another_build(self) -> None:
        # Same ship revision, a different list of battle files: not mounted, and `fleet` still takes the ship from it.
        with TemporaryDirectory() as folder:
            mods = Path(folder) / 'Mods'
            pack(mods, landship_revision.REVISION)
            record = json.loads((mods / mission.MANIFEST).read_bytes())
            gun = f'OBJECT/{next(iter(mission.OUTPOST_GUNS.values()))}.SGO'
            del record['files'][gun]
            for path in mission.EXPECTED:
                record['files'][path] = hashlib.sha256((mods / path).read_bytes()).hexdigest()
            (mods / mission.MANIFEST).write_text(json.dumps(record))
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                self.assertIsNone(mission.row(folder))
            self.assertIn('make_land_battleship.py fleet', said.getvalue())
            self.assertEqual(set(mission.read_ship(mods)), mission.EXPECTED)
            (mods / next(iter(mission.EXPECTED))).write_bytes(b'edited')
            with self.assertRaisesRegex(ValueError, 'does not match'):
                mission.read_ship(mods)

    def test_header(self) -> None:
        text = HEADER.read_text(encoding='utf-8')
        self.assertIn(f'revision={landship_revision.REVISION};', text)
        self.assertIn(f'#define LANDSHIP_REVISION {landship_revision.REVISION}\n', text)
        table = text.split('lowest[gunCount][bearings]={')[1].split('};')[0]
        rows = [[int(v) for v in row.split(',') if v.strip()] for row in re.findall(r'\{([^{}]+)\}', table)]
        self.assertEqual([len(row) for row in rows], [180] * 13)
        # The hull is nearly symmetrical, so opposite guns see nearly the same ship.
        for port, starboard in ((3, 4), (5, 6)):
            mirror = np.roll(rows[starboard][::-1], 1)
            self.assertLess(np.median(np.abs(np.subtract(rows[port], mirror))), 4)

    def test_solids_follow_the_surface(self) -> None:
        # A stepped block: the pieces cover both levels and leave the air over the lower one.
        grid = np.stack(np.meshgrid(np.arange(-10, 10.1, .5), np.arange(0, 12.1, .5), np.arange(-30, 30.1, .5)), -1).reshape(-1, 3)
        block = grid[(grid[:, 2] < 0) | (grid[:, 1] <= 5)]
        pieces = landship_collision.solids(block)
        self.assertLess(landship_collision.outside(block, pieces).max(), .5)
        air = np.array([(0., 11., 20.), (5., 10., 25.)])
        self.assertGreater(landship_collision.outside(air, pieces).min(), 2.)


if __name__ == '__main__':
    unittest.main()
