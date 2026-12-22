"""EDF4.1's nine online-only missions (pylib/edf41online.py): what is committed of them, their rows without a usable
source, and, with EDF4.1 here, the conversion of the player's files against the committed hashes."""
from __future__ import annotations

import json
import os
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import bvm41
import edf41friends
import edf41online as online
import export_edf41_assets as exporter
import gamedir
import make_edf5_campaign as campaign
import mdb
import rmpa_legacy

MISSIONS = campaign.edf41_text()['missions']
ONLINE = [m for m in MISSIONS if m.get('online')]


class Committed(unittest.TestCase):
    def test_nine_rows_without_their_content(self) -> None:
        """A public repository: names, map, hashes and our own Chinese briefing, never the script, 4.1's text or picture."""
        self.assertEqual([m['id'] for m in ONLINE], list(online.IDS))
        for m in ONLINE:
            self.assertEqual(set(m), {'id', 'online', 'map', 'weather', 'files', 'title', 'brief', 'sha'})
            self.assertEqual(set(m['brief']), {'SC', 'CN'})
            self.assertEqual(set(m['title']), set(campaign.LANGS))
            self.assertEqual(sorted(m['sha']), sorted(online.SCRIPTS))
            self.assertFalse(os.path.exists(os.path.join(campaign.EDF41, 'missions', m['id'])), m['id'])
        with open(campaign.EDF41_THUMBS, 'rb') as f:
            names = {x.name.upper() for x in mdb.rab_read(f.read()).files}
        self.assertFalse(names & {f'{mid}.DDS' for mid in online.IDS})

    def test_the_story_keeps_its_saves(self) -> None:
        """The rows moved: the layout before is a released one, every one of its missions has a row now."""
        rows = [{'key': k} for k in campaign.definition_keys(campaign.PACK41)]
        (marker, before), = campaign.older_layouts(campaign.PACK41, rows, False)
        self.assertEqual(marker, campaign.layout_id('EDF41', before))
        moved = campaign.legacy_map(before, rows)
        self.assertEqual(len(before), 89)
        self.assertNotIn(-1, moved)
        self.assertEqual(moved, sorted(set(moved)))

    def test_an_asset_pack_from_before_them_still_installs(self) -> None:
        """The installer's check takes a pack without the group; the developer's --check does not."""
        with tempfile.TemporaryDirectory(prefix='edf41-online-') as out:
            files = {}
            for rel in exporter.wanted():
                if rel in online.SOURCES:
                    continue
                path = os.path.join(out, *rel.split('/'))
                os.makedirs(os.path.dirname(path), exist_ok=True)
                with open(path, 'wb') as f:
                    f.write(b'x')
                files[rel] = {'size': 1, 'sha256': '2d711642b726b04401627ca9fbac32f5c8530fb1903cc4db02258717921a4881',
                              'source': [1, 1]}
            with open(os.path.join(out, 'EDF41ASSETS.json'), 'w', encoding='utf-8') as f:
                json.dump({'kind': 'edf41-assets', 'format': 1, 'files': files}, f)
            self.assertEqual(exporter.check(out, full=True), [])
            self.assertEqual(len(exporter.without_online(out)), len(online.SOURCES))
            made, why = online.load(out, MISSIONS)
        self.assertEqual((made, set(why)), ({}, set(online.IDS)))


class Rows(unittest.TestCase):
    def planned(self, loaded: tuple) -> list[dict]:
        root = tempfile.TemporaryDirectory(prefix='edf41-online-')
        self.addCleanup(root.cleanup)
        os.makedirs(os.path.join(root.name, 'Mods'))
        with patch.object(online, 'load', return_value=loaded):
            rows, _ = campaign.plan41(root.name, set(), 'edf41')
        return [r for r in rows if r['group'] == 'edf41']

    def test_what_cannot_be_made_is_a_placeholder_of_the_same_definition(self) -> None:
        script = '\0'.join(('app:/Map/NW_KOUSOUBLD01.mac', 'Cloudy')).encode('utf-16le')
        thumb = mdb.RabFile('x.dds', 0, 0, b'')
        good = {mid: online.Mission({'MISSION.BVM': script, 'MISSION.RMPA': b''}, {'JA': 'j', 'EN': 'e', 'KR': 'e'}, thumb)
                for mid in online.IDS}
        with_all = self.planned((good, {}))
        without = self.planned(({}, dict.fromkeys(online.IDS, 'no source')))
        self.assertEqual([r['key'] for r in with_all], [r['key'] for r in without])
        self.assertEqual(campaign.pack_digest(campaign.PACK41, with_all), campaign.pack_digest(campaign.PACK41, without))
        for a, b in zip(with_all, without):
            if a['path'] not in online.IDS:
                self.assertEqual(a, b)
                continue
            self.assertTrue(campaign.available(a))
            self.assertIs(campaign.pick_thumbs([a], {}, {'M.DDS': thumb}, {})[0].stored, thumb.stored)
            self.assertEqual(set(a['brief']), set(campaign.LANGS))
            self.assertFalse(campaign.available(b))
            self.assertIn('no source', b['brief']['SC'])
            self.assertEqual(set(b['brief']), set(campaign.LANGS))


ROOT41 = gamedir.find_other(gamedir.EDF41, near=gamedir.find())


@unittest.skipUnless(ROOT41, 'EDF4.1 not installed')
class Converted(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.made, cls.why = online.load(ROOT41, MISSIONS)

    def test_the_players_files_give_the_committed_missions(self) -> None:
        self.assertEqual((set(self.made), self.why), (set(online.IDS), {}))
        for m in ONLINE:
            made = self.made[m['id']]
            script = made.files['MISSION.BVM']
            self.assertEqual(online.first_map(script), (m['map'], m['weather']))
            self.assertEqual(bvm41.stack_check(bvm41.parse(script)), [])
            self.assertEqual(edf41friends.unknown(edf41friends.spawns(script)), [])
            self.assertGreater(len(rmpa_legacy.decode6(made.files['MISSION.RMPA'])[0]), 0)
            self.assertTrue(made.brief['JA'] and made.brief['EN'])
            dds = made.thumb.data
            self.assertEqual((dds[84:88], len(dds)), (b'DXT1', 128 + 110 * 55 * 8))

    def test_a_changed_script_is_refused(self) -> None:
        changed = [{**m, 'sha': {**m['sha'], 'MISSION.BVM': '0' * 64}} if m['id'] == 'M204' else m for m in ONLINE]
        made, why = online.load(ROOT41, changed)
        self.assertNotIn('M204', made)
        self.assertEqual(set(why), {'M204'})


if __name__ == '__main__':
    sys.exit(unittest.main())
