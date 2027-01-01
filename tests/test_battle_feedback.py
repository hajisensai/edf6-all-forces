"""Exercise the two deployments under a real drive journal in a temporary game.

Only the game/desktop side is simulated. The test must never launch a process.
"""
import contextlib
import io
import json
import os
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

from PIL import Image
import battle_feedback_run as check
import drive
import live_place
import perfrun
import remote_live


class FieldPreflight(unittest.TestCase):
    def test_laptop_inventory_never_combines_profiles(self):
        import remote_live_agent
        with tempfile.TemporaryDirectory() as game:
            active, resting = (Path(game, profile) for profile in ('Mods', 'Mods-AllForces'))
            for root in (active, resting):
                (root / 'MAP').mkdir(parents=True)
                (root / '.edf6vc_files.json').touch()
            for ext in ('MAC', 'MAD', 'STREAM'):
                (active / 'MAP' / ('AF_STEELTIDE.' + ext)).touch()
            (resting / 'MAP/AF_STEELTIDE.FRINGE').touch()
            self.assertEqual(remote_live_agent.field_profiles(game), [])
            (active / 'MAP/AF_STEELTIDE.FRINGE').touch()
            self.assertEqual(remote_live_agent.field_profiles(game), ['Mods'])

    def test_missing_or_mismatched_stream_fails_before_launch(self):
        import streamworld
        import streamworld_manifest as manifest
        name = check.steel_tide.PLAIN
        with tempfile.TemporaryDirectory() as temp:
            mods = Path(temp)
            (mods / 'MAP').mkdir()
            with self.assertRaisesRegex(FileNotFoundError, 'AF_STEELTIDE.STREAM'):
                check.prepare(temp, mods)
            points = [1., 2.]
            profile = SimpleNamespace(kind=1, seed=42, streamed_core=True, sea=0.,
                                      x0=0, x1=100, z0=0, z1=100, cols=2, rows=2,
                                      west=points, east=points, north=points, south=points, core=points * 2)
            fringe = manifest.pack(name, profile)
            (mods / f'MAP/{name}.FRINGE').write_bytes(fringe)
            path = mods / f'MAP/{name}.STREAM'
            pool = streamworld.pack_stream(streamworld.default_stream(streamworld.STEEL_POOL))
            path.write_bytes(pool)
            with self.assertRaisesRegex(ValueError, 'do not match'):
                check.require_streamed_field(mods)
            path.write_bytes(manifest.bind_pool(pool, fringe))
            check.require_streamed_field(mods)


class TemporaryGame(unittest.TestCase):
    def setUp(self):
        self.context = contextlib.ExitStack()
        self.addCleanup(self.context.close)
        self.enter = self.context.enter_context
        self.root = Path(self.enter(tempfile.TemporaryDirectory()))
        self.game = self.root/'game'
        self.out = self.root/'output'
        self.mods = self.game/'Mods'
        self.enter(contextlib.redirect_stdout(io.StringIO()))
        self.enter(patch.dict(os.environ, {live_place.HERE: '1'}))
        self.enter(patch.object(check.gamedir, 'find_or_dev', return_value=str(self.game)))
        self.enter(patch.object(drive, 'game_pids', return_value=[]))
        self.enter(patch.object(drive, 'launch', side_effect=AssertionError('no live process')))
        self.enter(patch.object(drive, 'command', self.command))
        self.enter(patch.object(drive, 'key', self.key))
        self.enter(patch.object(drive, 'rows', lambda _: self.rows))
        self.enter(patch.object(drive, 'shot', self.shot))
        self.enter(patch.object(drive, '_session', self.session))
        self.clock = 0.
        self.enter(patch.object(check, 'time', SimpleNamespace(monotonic=lambda: self.clock,
                                                              sleep=self.advance)))
        self.scripts = [{key: f'{name}.{key}'.encode() for key in check.PAIR} for name, _ in check.SCENES]
        self.enter(patch.object(check, 'prepare', return_value=self.scripts))
        self.files = {key: self.root/'built'/key for key in check.sources()}
        self.enter(patch.object(check, 'sources', return_value=self.files))
        for name, source in self.files.items():
            source.parent.mkdir(exist_ok=True, parents=True)
            source.write_bytes(('new '+name).encode())
        self.original = {k: ('old '+k).encode() for k in [*self.files, check.MAP, *check.PAIR]}
        del self.original[check.AUTOPILOT]
        self.original[perfrun.INI_DEST] = b'[VehicleCrew]\r\nTestRangeContent=6\r\n'
        for dest, data in self.original.items():
            target = self.mods/dest
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
        (self.game/'EDF.dll').write_bytes(b'game')
        self.log = Path(perfrun.plugin_log(str(self.game)))
        self.log.write_bytes(b'COMBINED_ARMS deployed local player OLD\n')
        self.rows = []
        self.sessions = self.entry = 0
        self.wrong = False
        self.damage = None
        self.reject_protect = False
        self.stale_alarm = False

    def advance(self, delta):
        self.clock += delta
        if not self.entry and self.clock >= 90:
            self.entry += 1
            if self.stale_alarm:
                with self.log.open('ab') as f:
                    f.write(b'UNDERGROUND player A5 went under the ground at (-20,-64,-470): falling\n')
            self.rows += [' CYCLE 1/1 left: Result_Offline skipped (no result screen, nothing saved)',
                          ' CYCLE 1/1 entered: the mission runs (row 8)',
                          ' CYCLE done: left and entered again 1 times']

    def shot(self, file, window):
        self.assertEqual(window, 40)
        im = Image.new('RGB', (480, 270), '#336644')
        im.paste('#eeeeaa', (20, 10, 180, 60))
        im.save(file)

    def entered(self, game):
        prefix = 'RUNNING'
        row = 7 if self.wrong and self.entry else 8
        self.rows += [' RANGE mode 2 (content id 6) made current', ' CYCLE 0/1 entered: the mission runs (row 8)',
                      f' {prefix}: the mission runs (row {row}, difficulty 1, mode 2, content id 6)']
        for name in check.PAIR:
            self.assertEqual((self.mods/name).read_bytes(), self.scripts[self.entry][name])
        with self.log.open('ab') as f:
            f.write(b'[12:10:00.000] MISSION start: per-object state dropped, resources preloaded\nSTREAMWORLD live on AF_STEELTIDE: ready\nCOMBINED_ARMS bound CSAR\n')

    def command(self, game, text, gate):
        if text.startswith('running'):
            self.assertEqual(text, 'running\ncycle 1 900')
            self.entered(game)
        else:
            self.assertEqual(text, 'probe mushroom protect')
            self.rows.append(' MUSHROOM QA refused: no cycle' if self.reject_protect else
                             ' MUSHROOM QA protect player=A5 before=211.00 hp=200000.00')

    def key(self, game, spec, ms, gate):
        self.assertEqual(spec, 'enter')
        self.assertTrue(check.protected(self.rows[-1]))
        with self.log.open('ab') as f:
            f.write(check.DEPLOYED+b'\n')
            f.write(b'ANT BURROW breach surface=1 moved=0 at -60.0 0.0 -420.0\n'*10 if not self.entry else
                    b'MECHWORM spawned at (240, -32, -725)\nMECHWORM carry actor=player object=A5\n'
                    b'MECHWORM swallow pulse=1 distance=0.8 amount=300.0\n'
                    b'MECHWORM release actor=player same=1 alive=1 at=(0.0,2.0,-300) measured=1 floor=0.0\n')

    def session(self, game, mission, difficulty, seconds, keep, put_back, silent, **kwargs):
        self.assertEqual((mission, difficulty), ('range:8', 1))
        self.assertFalse(kwargs['audible'])
        self.assertFalse(kwargs['nudge'])
        self.assertIn('D3DCalls=0', kwargs['ini'])
        self.assertEqual(kwargs['extra'], ('running', 'cycle 1 90'))
        self.sessions += 1
        auto = self.mods/check.AUTOPILOT
        auto.write_bytes(self.files[check.AUTOPILOT].read_bytes())
        try:
            for pair in kwargs['place']:
                src, _, dest = pair.partition('=')
                drive.place_file(game, dest, Path(src).read_bytes())
            raw = drive.ini_with(game, kwargs['ini'])
            drive.place_file(game, perfrun.INI_DEST, raw)
            if self.damage:
                (self.mods/self.damage).write_bytes(b'unexpected')
            self.entered(game)
            kwargs['gate'].started = SimpleNamespace(hwnd=40, alive=lambda: True)
            kwargs['during']()
            self.rows.append(' AUDIO muted peak=0.000 sessions=1 reads=12 packets=85')
            Path(keep).write_text('\n'.join(self.rows), encoding='utf-8')
            return 0
        finally:
            auto.unlink()
            put_back[0] = drive.restore_placed(game)
            silent[0] = True

    def go(self):
        return check.launch(self.out)

    def restored(self):
        self.assertEqual(self.sessions, 1)
        self.assertFalse(Path(drive.placed_dir(str(self.game))).exists())
        for name, data in self.original.items():
            self.assertEqual((self.mods/name).read_bytes(), data)

    def test_ant_armour_refresh_only_after_live_exit(self):
        def encounter(*args):
            self.key(*args)
            if self.entry == 0:
                with self.log.open('ab') as f:
                    f.write(b'MECHWORM spawned at (240, -32, -725)\nMECHWORM carry actor=player object=A5\n'
                            b'MECHWORM swallow pulse=1 distance=0.8 amount=300.0\n'
                            b'MECHWORM release actor=player same=1 alive=1 at=(0.0,2.0,-300) measured=1 floor=0.0\n')
        with patch.object(drive, 'key', encounter):
            self.assertEqual(self.go(), 0)
        receipt = self.out / 'receipt.json'
        record = json.loads(receipt.read_bytes())
        self.assertEqual([s['rearmed'] for s in record['scenes']], [True, False])
        record['scenes'][1]['rearmed'] = True
        receipt.write_text(json.dumps(record))
        self.assertFalse(check.replay(self.out)['verified'])
        for tag in (b'alive=0', b'same=0', b'measured=0'):
            raw = b'MECHWORM release actor=player same=1 alive=1 at=(0,2,0) measured=1 floor=0'
            self.assertFalse(check.live_exit(raw.replace(tag[:-1]+b'1', tag)))

    def test_one_launch_real_placement_and_replay(self):
        self.assertEqual(self.go(), 0)
        self.assertEqual(self.entry, 1)
        self.restored()
        self.assertEqual(check.main([str(self.out), '--report']), 0)
        self.assertEqual(self.sessions, 1)
        for log in ('vehiclecrew.log', 'autopilot.log'):
            path = self.out/log
            saved = path.read_bytes()
            path.write_bytes(saved + b'damaged')
            self.assertFalse(check.replay(self.out)['verified'])
            path.write_bytes(saved)
        for key, value in [('driver', 1), ('running', True), ('unrestored', ['old']),
                           ('journal', True), ('settings', []), ('engine', None)]:
            with self.subTest(bad=key):
                path = self.out/'receipt.json'
                baseline = path.read_bytes()
                meta = json.loads(baseline)
                meta[key] = value
                path.write_text(json.dumps(meta), encoding='utf-8')
                self.assertFalse(check.replay(self.out)['verified'])
                path.write_bytes(baseline)
        image = self.out/'burrow-450.png'
        old = image.read_bytes()
        Image.new('RGB', (480, 270)).save(image)
        self.assertFalse(check.replay(self.out)['capture_ok'])
        image.write_bytes(old)
        (self.out/'battle.log').write_bytes((self.out/'burrow.log').read_bytes())
        self.assertEqual(check.main([str(self.out), '--report']), 1)

    def test_interrupted_switch_does_not_enter_second_mission(self):
        write = drive.replace_placed
        def interrupted(game, dest, data):
            if dest == check.PAIR[1]:
                raise OSError('test switch')
            write(game, dest, data)
        with patch.object(drive, 'replace_placed', interrupted):
            self.assertEqual(self.go(), 1)
        self.assertEqual(self.entry, 0)
        self.restored()

    def test_wrong_mission_not_credited(self):
        self.wrong = True
        self.assertEqual(self.go(), 1)
        self.restored()
        self.assertEqual(check.report(self.out), 1)

    def test_wrong_fleet_retained_and_report_fails(self):
        self.damage = check.FLEET
        self.assertEqual(self.go(), 1)
        self.assertEqual((self.mods/check.FLEET).read_bytes(), b'unexpected')
        self.assertEqual(self.entry, 0)
        self.assertIn(check.FLEET, json.loads((self.out/'receipt.json').read_bytes())['unrestored'])

    def test_withdrawal_ends_rescue_wait_and_keeps_restoration_verifiable(self):
        original = self.entered

        def no_aircraft(game):
            original(game)
            self.log.write_bytes(self.log.read_bytes().replace(b'COMBINED_ARMS bound CSAR', b'waiting'))

        with patch.object(self, 'entered', side_effect=no_aircraft):
            self.assertEqual(self.go(), 1)
        self.restored()
        self.assertEqual(self.clock, 90)
        self.assertFalse(any('MUSHROOM QA' in row for row in self.rows))
        proof = check.replay(self.out)
        self.assertTrue(proof['restored'])
        self.assertTrue(proof['logs_intact'])
        self.assertEqual(proof['deployments'], 0)
        self.assertIn('expected two deployments, observed 0', proof['problems'])
        self.assertFalse(proof['capture_ok'])
        self.assertFalse(proof['verified'])

    def test_reentry_cannot_supply_previous_rescue_or_armour(self):
        gate = drive.Gate()
        self.rows = [' RANGE mode 2 (content id 6) made current',
                     ' RUNNING: the mission runs (row 8, difficulty 1, mode 2, content id 6)',
                     ' CYCLE 0/1 entered: the mission runs (row 8)',
                     ' CYCLE 1/1 leaving: MissionMgr::End(ABORT)',
                     ' CYCLE 1/1 entered: the mission runs (row 8)']
        with patch.object(drive, 'command') as command, patch.object(drive, 'key') as key:
            with self.assertRaisesRegex(RuntimeError, 'Mission left before'):
                check._entered(str(self.game), gate, lambda: b'COMBINED_ARMS bound CSAR', 0, (8, 6))
            command.assert_not_called()
            key.assert_not_called()

    def test_protection_is_mandatory(self):
        self.reject_protect = True
        self.assertEqual(self.go(), 1)
        self.assertEqual(self.entry, 0)
        self.restored()

    def test_alarm_while_leaving_belongs_to_first_scene(self):
        self.stale_alarm = True
        self.assertEqual(self.go(), 1)
        self.restored()
        result = check.replay(self.out)
        self.assertEqual(result['scenes']['burrow']['under'], 1)
        self.assertEqual(result['scenes']['battle']['under'], 0)

    def test_no_laptop_cannot_start_here(self):
        with patch.dict(os.environ, {live_place.HERE: ''}):
            self.assertEqual(check.main([str(self.out)]), 76)
        with patch.object(perfrun, 'ROOT', str(self.root)):
            self.assertEqual(check.main([str(self.out)]), 76)
        self.assertFalse(self.out.exists())
        self.assertEqual(self.sessions, 0)


class ReceivingEvidence(unittest.TestCase):
    def test_full_minutes_only_and_time_wrap(self):
        start = '[23:59:48.530] COMBINED_ARMS deployed local player role=1'
        held = '[00:00:05.000] WASTEDFIRE AAA: 4 hits on FFF hurt nothing: its fire at it held 6 s, teams 1 on 2, flags 00000004, 8 more held since'
        end = '[00:00:48.530] end'
        roll = check.battle_signals
        value = roll(chr(10).join([start, held, end]))
        self.assertEqual(value['full_minutes'], [1])
        self.assertEqual(value['flag_zero'], 1)
        self.assertTrue(value['below_limit'])
        self.assertFalse(roll(chr(10).join([start, held]))['below_limit'])
        self.assertFalse(roll(chr(10).join([start] + [held]*500 + [end]))['below_limit'])
        self.assertFalse(roll(chr(10).join([start, held.partition('teams')[0], end]))['below_limit'])
        self.assertFalse(roll(chr(10).join([start, end, held]))['reliable_clock'])
        late = held.replace('00:00:05', '00:00:50')
        self.assertFalse(roll('\n'.join([start, late]))['below_limit'])

    def test_real_shape_rows(self):
        actual = check.battle_signals(chr(10).join([
            'AIRFRAME coarse shape=42 boxes=338->16 span=20.0,10.0,30.0 volume=1.4x',
            'AIRFRAME coarse shape=42 boxes=338->17 span=20.0,10.0,30.0 volume=1.4x',
            'BODY506 airframe compound: vehicle=6 mark=1 shape=B coarse=00000',
            'BODY506 airframe compound: vehicle=7 mark=1 shape=C coarse=AF876',
            'PERF BODIES WAKE FAULT reason=example',
        ]))
        self.assertEqual(actual['coarse_shapes'], 1)
        self.assertEqual(actual['coarse_airframes'], 1)
        self.assertEqual(actual['wake_rows'], 0)
        self.assertEqual(actual['wake_faults'], 1)


class Handoff(unittest.TestCase):
    def test_output_directory_is_not_an_upload(self):
        with tempfile.TemporaryDirectory() as tmp:
            existing = Path(tmp)/'existing'
            existing.mkdir()
            self.assertFalse(check.needs_laptop([str(existing), '--report']))
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                check.needs_laptop([str(existing)])
        for name in ('../escape', 'out/../outside', 'config=folder', 'a.txt,b.txt',
                     'out', 'foo/symbols/bar', 'saves-before/capture', 'dir/.temp', 'job/__pycache__'):
            with self.assertRaises(SystemExit):
                check.needs_laptop([name])

    def test_script_alias_does_not_send_local_inputs(self):
        for name in ('./tests/autopilot/battle_feedback_run.py', 'tools/../tests/autopilot/battle_feedback_run.py',
                     str(Path(remote_live.ROOT)/remote_live.FIELD_CHECK)):
            self.assertEqual(remote_live.canonical_script(name), remote_live.FIELD_CHECK)
            with tempfile.TemporaryDirectory() as root, patch.object(remote_live, 'OUT', root), \
                    patch.object(remote_live, 'job_files', return_value=[]), \
                    patch.object(remote_live, 'localize', side_effect=AssertionError('unexpected input transfer')), \
                    patch.object(remote_live, 'ensure_python', side_effect=AssertionError('unexpected upload')), \
                    self.assertRaises(SystemExit):
                remote_live.upload({}, [name, 'a.txt,b.txt'], False)

    def test_packages_exact_artifacts(self):
        seen = []
        def exists(name):
            seen.append(Path(name).name)
            return True
        with patch.object(remote_live.os.path, 'isfile', side_effect=exists), \
                patch.object(remote_live.subprocess, 'run', return_value=SimpleNamespace(stdout=b'')):
            items = remote_live.job_files(remote_live.FIELD_CHECK)
        self.assertEqual(set(items), set(remote_live.BUILT) | {remote_live.NATIVE, 'build/tools/EDF6LandBattleship.dll'})
        self.assertIn('EDF6LandBattleship.dll', seen)


if __name__ == '__main__':
    unittest.main()
