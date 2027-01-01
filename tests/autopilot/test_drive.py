"""Offline driver regressions: no game process, window or installation is touched."""
import ast
import hashlib
import ctypes
import io
import builtins
import json
import os
import sys
import importlib.util
from pathlib import Path
import tempfile
import unittest
from contextlib import contextmanager, redirect_stdout
from unittest.mock import Mock, patch


os.environ['EDF6_LIVE_HERE'] = '1'   # its launches are fakes: nothing to hand to a laptop (pylib/live_place.py)
spec = importlib.util.spec_from_file_location('autopilot_drive', Path(__file__).with_name('drive.py'))
drive = importlib.util.module_from_spec(spec)
with patch.object(ctypes, 'WinDLL', side_effect=lambda *a, **k: Mock()):
    spec.loader.exec_module(drive)
REAL_WATCH = drive.DesktopWatch
SILENT = f'[ 200.0 s] {drive.MUTED}0.000 sessions=1 reads=900 packets=4000'   # the plugin's row of a silent run


@contextmanager
def use_test_drive():
    # Restoring all of sys.modules unloads newly imported native extensions such as NumPy.
    missing = object()
    prior = sys.modules.get('drive', missing)
    sys.modules['drive'] = drive
    try:
        yield
    finally:
        if prior is missing:
            sys.modules.pop('drive', None)
        else:
            sys.modules['drive'] = prior


class QuietWatch:
    """DesktopWatch without its sampling thread (user32 is a Mock here)."""
    def start(self):
        return self

    def stop(self):
        pass

    def nudge(self):
        return 'nudged'

    def report(self):
        return 'desktop: quiet'


class ResidencyReceiptTest(unittest.TestCase):
    def test_coverage_is_per_publication_and_fence(self):
        from dxr_residency_audit import audit
        rows = [
            'GPUFX world map A: preset A',
            'DXRTRACE submit fence=1 scene=1 time_ms=1 pages=5 primary=5 plan=12 sent=8 invalid=0 provisional=0',
            'DXRTRACE done fence=1 latency_ms=1',
            'DXRTRACE submit fence=2 scene=1 time_ms=4 pages=5 primary=5 plan=12 sent=10 invalid=2 provisional=0',
            'DXRTRACE submit fence=3 scene=2 time_ms=6 pages=5 primary=5 plan=12 sent=12 invalid=0 provisional=0',
            'GPUFX world map B: preset B',
            'DXRTRACE done fence=2 latency_ms=7',
            'DXRTRACE submit fence=4 scene=3 time_ms=8 pages=3 primary=2 plan=2 sent=2 invalid=0 provisional=1',
            'DXRTRACE done fence=4 latency_ms=1',
        ]
        first, second = audit('\n'.join(rows))
        self.assertEqual((first['completed'], first['pending'], first['covered']), (2, 1, 1))
        self.assertEqual((first['max_recovery_ms'], first['invalidated_frames']), (10, 1))
        self.assertEqual(second['incomplete'][0]['min_missing'], 1)
        for extra in (rows[-1], rows[1], 'DXRTRACE done fence=7 latency_ms=0'):
            with self.assertRaises(ValueError):
                audit('\n'.join(rows+[extra]))


class MixedFlightTest(unittest.TestCase):
    flight = 'JET v=B fighter patrol y=41 clear=36 ceil=300 spd=89/210 real=77 vy=5'
    log = '\n'.join(('registered EDF6VC_FixedWing: class -> OK',
                     'FIXEDWING create object=C', 'FIXEDWING create object=D',
                     'TESTBOARD v=A Helicopter410: the player put into it',
                     'TESTBOARD: the player is aboard', flight,
                     'SEAT v=A the player moved seat 0 -> 1',
                     'HELI v=A the player is off: stock params back', flight,
                     'SEAT v=A the player moved seat 1 -> 0',
                     'HELI v=A player flight: top 65 m/s', flight,
                     'WIND listener=0 velocity=8 aircraft=0 rho=1 rel=8 q=32'))

    def test_transient_canopy_key_and_cockpit_only_cycle(self):
        with use_test_drive():
            import wind_flight_run as run
        with patch.dict('os.environ',{'EDF6_TEST_CANOPY_KEY':'previous'}):
            with run.canopy_session(True):
                self.assertEqual(run.os.environ['EDF6_TEST_CANOPY_KEY'],'219')
            self.assertEqual(run.os.environ['EDF6_TEST_CANOPY_KEY'],'previous')
            with self.assertRaises(RuntimeError),run.canopy_session(False):
                self.assertNotIn('EDF6_TEST_CANOPY_KEY',run.os.environ)
                raise RuntimeError('interrupted')
            self.assertEqual(run.os.environ['EDF6_TEST_CANOPY_KEY'],'previous')

        closed='WIND listener=0 velocity=110 open=0.00 aircraft=1 cockpit=1 vent=0 seat=0 vehicle=A'
        opened=closed.replace('open=0.00','open=1.00').replace('vent=0','vent=1')
        low='WIND jet loops EAS=400 km/h share=52 q=6000 exposure=0.28 side=0 listener=0'
        high=low.replace('0.28','1.00')
        first='WIND acoustic canopy open v=A seat=0 cockpit=1 key=0xDB probe=1'
        second=first.replace('open','closed')
        good='\n'.join(('WIND canopy probe virtual=1 offlineLaunch=1',
                        'TESTBOARD v=A EDF6VC_FixedWing: the player put into it',
                        'PJET v=A boarded: fighter, hp 1400/1400, parked at (0,3,0)',
                        'WIND canopy binding saved=0x0 selected=0xDB v=A seat=0 mark=7201',
                        closed,low,first,opened,high,second,closed,low,'FP off (key 0x56)'))
        self.assertEqual(run.canopy_cycle_errors(good,'fighter'),[])
        for old,new in ((first,second),(second,''),('parked at','air at'),('mark=7201','mark=7202'),
                        ('offlineLaunch=1','offlineLaunch=0'),(opened,opened.replace('cockpit=1','cockpit=0')),
                        (opened,opened.replace('vehicle=A','vehicle=B')),(high,low),
                        (first,'FP off (key 0x56)\n'+first),(second,second+'\n'+first),
                        (second+'\n'+closed,second+'\n'+opened)):
            with self.subTest(old=old):
                self.assertTrue(run.canopy_cycle_errors(good.replace(old,new),'fighter'))

    def test_combat_requires_enemy_identity_and_ammo_decrease(self):
        with use_test_drive():
            import wind_flight_run as run
        report='\n'.join(("JET v=BB is the enemy's: team 1",
                           'JET v=AA fighter chase y=80 clear=75 real=89 vy=5 target=BB(air) dist=80 guns=999 msl=4',
                           'JET v=BB fighter chase y=81 clear=76 real=87 vy=5 target=AA(air) dist=80 guns=999 msl=4',
                           'JET v=AA fighter chase y=82 clear=77 real=88 vy=5 target=BB(air) dist=75 guns=992 msl=4'))
        self.assertEqual(run.combat_errors(report),[])
        for old,new in (('team 1','team 2'),('guns=992','guns=999'),('target=BB','target=CC'),('real=87','real=0')):
            with self.subTest(old=old):
                self.assertTrue(run.combat_errors(report.replace(old,new)))

    def test_switch_requires_one_real_roundtrip_and_another_flying_wing(self):
        with use_test_drive():
            import wind_flight_run as run
        self.assertEqual(run.seat_switch_errors(self.log), [])
        for old, new in [('seat 0 -> 1', 'seat 0 -> 2'), ('seat 1 -> 0', 'seat 2 -> 0'),
                         ('the player is off:', 'no release'), ('player flight:', 'no pilot'),
                         ('real=77', 'real=0'), ('JET v=B', 'JET v=A'), ('clear=36', 'clear=1'),
                         ('stock params back\n'+self.flight, 'stock params back'),
                         ('WIND listener', 'HELI v=B tune: stock\nWIND listener'),
                         ('WIND listener', 'SEAT v=A the move 1 -> 0 faulted: reset\nWIND listener')]:
            with self.subTest(old=old):
                self.assertTrue(run.seat_switch_errors(self.log.replace(old, new)))

    def test_switch_verifies_the_requested_build_while_mounted(self):
        from contextlib import nullcontext
        with use_test_drive():
            import wind_flight_run as run
        with tempfile.TemporaryDirectory() as folder:
            temp=Path(folder)
            plugin=temp/'Mods'/'Plugins'/'EDF6VehicleCrew.dll'
            plugin.parent.mkdir(parents=True)
            plugin.write_bytes(b'installed')
            crew=temp/'current.dll'
            crew.write_bytes(b'fresh')
            import fixed_wing
            import sgo
            objects=temp/'Mods'/'OBJECT'
            objects.mkdir()
            for name, mark in fixed_wing.MARKS.items():
                data=sgo.write(0x102, {fixed_wing.CLASS_KEY:fixed_wing.LEGACY,
                                      'mission_setup':[0,[mark]],'vehicle_setup':[0,[mark]]})
                (objects/(name.upper()+'.SGO')).write_bytes(data)
            for mount in (True,False):
                out=temp/str(mount)
                def session(*args, **options):
                    self.assertFalse(options['audible'])
                    self.assertFalse(options['nudge'])
                    self.assertIn('TestBoardVehicle=Helicopter410',options['ini'])
                    self.assertNotIn('WindCanopyKey=219',options['ini'])
                    self.assertNotIn('EDF6_TEST_CANOPY_KEY',run.os.environ)
                    self.assertIn(f'{crew.resolve()}=Plugins/EDF6VehicleCrew.dll',options['place'])
                    wings=[p for p in options['place'] if '=OBJECT/' in p]
                    self.assertEqual(len(wings),2)
                    for pair in wings:
                        src,_,rel=pair.partition('=')
                        self.assertEqual(sgo.read(Path(src).read_bytes())[1][fixed_wing.CLASS_KEY],fixed_wing.FACTORY)
                        self.assertEqual(sgo.read((temp/'Mods'/rel).read_bytes())[1][fixed_wing.CLASS_KEY],fixed_wing.LEGACY)
                    if mount:
                        plugin.write_bytes(crew.read_bytes())
                    options['during']()
                    plugin.write_bytes(b'installed')
                    return 0
                with (patch.object(sys,'argv',['test',str(out),'--crew',str(crew),'--seat-switch','--mixed','--aircraft','heli']),
                      patch.object(run.gamedir,'find_or_dev',return_value=folder),
                      patch.object(run.gamelease,'lease',return_value=nullcontext()),
                      patch.object(run.drive,'game_pids',return_value=[]),
                      patch.object(run.drive,'test_mount',return_value=nullcontext()),
                      patch.object(run.gen,'write_scenario',return_value=[]) as write,
                      patch.object(run.gen,'restore_scenario') as restore,
                      patch.object(run.drive,'run',side_effect=session),
                      patch.object(run.drive,'key') as key, patch.object(run.time,'sleep'),
                      patch.object(run.perfrun,'plugin_log',return_value=str(temp/'crew.log')),
                      patch.object(run.perfrun,'log_mark',return_value=0),
                      patch.object(run.perfrun,'run_log',return_value=self.log.encode()),
                      redirect_stdout(io.StringIO())):
                    self.assertEqual(run.main(),0 if mount else 1)
                restore.assert_called_once_with(folder)
                plan=write.call_args.args[1]
                self.assertEqual(plan.friends,{'edf6tr_jet_fighter_mission':1})
                self.assertIn('edf6tr_vehicle410_heli_mission',plan.vehicles)
                self.assertEqual([k.args[1] for k in key.call_args_list],
                                 ['31','32','31','space+pad_lt','space+pad_lt+stick_up'] if mount else [])
                self.assertEqual(plugin.read_bytes(),b'installed')


class DriverTest(unittest.TestCase):
    def test_install_explicit_probe_snapshot(self):
        snapshot = self.root / 'pinned.dll'
        snapshot.write_bytes(b'known probe ' + drive.MUTED.encode() + b' EDF6_AUTOPILOT_RUN')
        drive.install(self.game, str(snapshot))
        installed = self.plugins / (drive.NAME + '.dll')
        self.assertEqual(installed.read_bytes(), snapshot.read_bytes())
        drive.uninstall(self.game)
        self.assertFalse(installed.exists())

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix=f'drive-{os.getpid()}-')
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.game = str(self.root / 'game')
        self.plugins = Path(drive.plugins(self.game))
        self.plugins.mkdir(parents=True)
        src = self.root / 'build' / 'tools'
        src.mkdir(parents=True)
        (src / (drive.NAME + '.dll')).write_bytes(b'test plugin ' + drive.MUTED.encode() + b' EDF6_AUTOPILOT_RUN')
        self.root_patch = patch.object(drive, 'ROOT', str(self.root))
        self.root_patch.start()
        self.addCleanup(self.root_patch.stop)
        # main() queues for the game (pylib/gamelease.py): this scratch game's queue stays in the temp folder.
        queue = patch.dict('os.environ', {'EDF6_QUEUE_DIR': str(self.root / 'queues')})
        queue.start()
        self.addCleanup(queue.stop)
        os.environ.pop('EDF6_D3D_CALLS', None)
        os.environ.pop('EDF6_D3D_CALLS_UPLOAD', None)
        upload = patch('testhub.submit_calls', side_effect=AssertionError('unexpected calls submission'))
        self.submit = upload.start()
        self.addCleanup(upload.stop)
        self.pid_patch = patch.object(drive, 'game_pids', return_value=[])
        self.pids = self.pid_patch.start()
        self.addCleanup(self.pid_patch.stop)
        self.watch_patch = patch.object(drive, 'DesktopWatch', QuietWatch)
        self.watch_patch.start()
        self.addCleanup(self.watch_patch.stop)

    def child(self, pid, hwnd=1, launcher=2):
        started = drive.gamelaunch.Game(pid, hwnd, launcher, 0x123456789)
        started.alive = lambda: pid in self.pids()
        return started

    def path(self, ext):
        return self.plugins / (drive.NAME + ext)

    def test_live_rounds(self):
        with use_test_drive():
            import live
            self.assertIs(live.drive, drive)
            ini = self.plugins / 'EDF6VehicleCrew.ini'
            original = b'\xef\xbb\xbf[VehicleCrew]\r\nTestRangeContent=68\r\nObjectUpdateMT=0\r\n'
            ini.write_bytes(original)
            case = self.root / 'live.json'
            case.write_text('{"steps":["mem","expect MEM cmd commit"]}')
            job = live.Live(self.game, case, None, self.root)
            drive.place_file(self.game, live.perfrun.INI_DEST, job.payload)
            log = Path(job.crew)
            log.write_bytes(b'[0] LIVEPERF ready\r\n')
            auto = Path(job.auto)
            auto.write_text('[0] RUNNING: the mission runs (row 0, difficulty 1, mode 7, content id 68)\n')
            self.pids.return_value = [7]
            commands = []

            def send(game, text, gate):
                commands.append(text)
                self.assertEqual(gate, job.gate)
                with auto.open('a') as f:
                    f.write('[1] CMD ' + text + '\n')
                    if text == 'mem':
                        f.write('[1] MEM cmd commit 100 MB\n')
                    else:
                        f.write('[2] NEXT 1 entered: the mission runs (row 0, difficulty 1, mode 7, content id 68)\n')
                        with log.open('a') as crew:
                            crew.write('[2] HAVOKMT reset: requested=0\n[3] LIVEPERF ready\n')

            def reload_ini(game, dest, payload):
                replace(game, dest, payload)
                with log.open('a') as f:
                    f.write('[2] CONFIG reloaded\n')
                    f.write('[2] OBJMT active=' + live.value(payload, 'ObjectUpdateMT') + '\n')

            def paused(_):
                if job.round == 1:
                    case.write_text('{"ini":{"ObjectUpdateMT":1}}')
                elif job.round == 2:
                    case.write_text('{"ini":{"HavokMultithread":0}}')
                elif job.round == 3:
                    raise drive.RunEnded('complete')

            replace = drive.replace_placed
            with patch.object(drive, 'command', send), patch.object(job, 'pause', paused), \
                    patch.object(drive, 'replace_placed', reload_ini):
                job.watch()
            self.assertTrue(job.ok)
            self.assertEqual((job.round, job.entry), (3, 1))
            self.assertEqual(commands, ['mem', 'next range 1'])
            self.assertEqual(live.value(ini.read_bytes(), 'ObjectUpdateMT'), '0')
            self.pids.return_value = []
            self.assertTrue(drive.restore_placed(self.game))
            self.assertEqual(ini.read_bytes(), original)

    def test_live_rejects_invalid_and_stale(self):
        with use_test_drive():
            import live
            for raw in (b'{"mission":"1","steps":["quit"]}', b'{"mission":"1","ini":{"MaxFrameLatency":2}}',
                        b'{"mission":"1","steps":["probe a\\nquit"]}', b'{"mission":"1","difficulty":5}',
                        b'{"mission":"1","ini":{"FrameRateCap":60}}', b'{"mission":"range"}', b'{'):
                with self.assertRaises(ValueError):
                    live.parse(raw, self.game)
            log = self.plugins / 'EDF6VehicleCrew.log'
            log.write_bytes(b'[1] HAVOKMT reset: requested=1\r\n[2] HAVOKMT 4 worker threads process\r\n')
            mark = live.perfrun.log_mark(str(log))
            with log.open('ab') as f:
                f.write(b'[3] HAVOKMT reset: requested=1\r\n')
            with patch.object(live.perfrun, 'RELOAD_TIMEOUT', 1), \
                    patch.object(live.perfrun.time, 'monotonic', side_effect=[0, 0, 2]), \
                    patch.object(live.perfrun.time, 'sleep'):
                self.assertTrue(live.perfrun.wait_havok(str(log), mark, '1', drive.Gate()))
            with log.open('ab') as f:
                f.write(b'[4] HAVOKMT 4 worker threads process\r\n')
            self.assertIsNone(live.perfrun.wait_havok(str(log), mark, '1', drive.Gate()))
            leg = live.perfrun.leg_option('stress:1')
            for name, stays in (('HavokMultithread', False), ('LoadTimeProbe', False), ('ObjectUpdateMT', True)):
                legs = live.perfrun.flip_legs([leg], [name + '=0'], 2)
                self.assertEqual([l['stay'] for l in legs], [False, stays, stays, stays])
            for setting in ('MaxFrameLatency=1', 'FrameRateCap=55', 'HavokMultithread=2'):
                with self.assertRaises(SystemExit):
                    live.perfrun.flip_legs([leg], [setting], 1)

    def test_live_preserves_external_change_and_failed_swap(self):
        import modfiles
        file = self.plugins / 'test.ini'
        dest = 'Plugins/test.ini'
        file.write_bytes(b'original')
        drive.place_file(self.game, dest, b'first')
        file.write_bytes(b'external')
        with self.assertRaises(RuntimeError):
            drive.replace_placed(self.game, dest, b'second')
        self.assertEqual(file.read_bytes(), b'external')
        file.write_bytes(b'first')
        write = modfiles.atomic_write

        def fail_swap(path, data, **kwargs):
            if Path(path) == file:
                raise OSError('disk full')
            write(path, data, **kwargs)

        with patch.object(modfiles, 'atomic_write', fail_swap), self.assertRaisesRegex(OSError, 'disk full'):
            drive.replace_placed(self.game, dest, b'second')
        self.assertEqual(drive._manifest(self.game)[0]['previous_sha256'], drive._sha(file))
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(file.read_bytes(), b'original')

    def test_live_havok_abba(self):
        with use_test_drive():
            import busy_gate
            import perfrun
            _, opts = perfrun.options(['stress:1', '--flip', 'HavokMultithread=0', '--dll', 'installed'])
            legmarks = [{} for _ in range(4)]
            ini = self.plugins / 'EDF6VehicleCrew.ini'
            ini.write_bytes(b'[VehicleCrew]\nHavokMultithread=1\nTestRangeContent=68\n')
            log = Path(perfrun.plugin_log(self.game))
            state = {'gate': drive.Gate(), 'ini': ini.read_bytes(), 'launch_mark': perfrun.log_mark(str(log)),
                     'busy': busy_gate.Busy(probe=busy_gate.Load)}   # never this machine's own load
            drive.place_file(self.game, perfrun.INI_DEST, state['ini'])
            log.write_text('[0] LIVEPERF armed\n')
            samples, rows = [], []
            replace = drive.replace_placed

            def reload_ini(game, dest, payload):
                replace(game, dest, payload)
                with log.open('a') as f:
                    f.write('[0] CONFIG reloaded\n')

            def enter(game, cmd, gate):
                stage = f'NEXT {len(rows)} entered' if rows else 'RUNNING'
                rows.append('[0] ' + stage + ': the mission runs (row 0, difficulty 1, mode 7, content id 68)')
                enabled = drive.pack_content(game, 'HavokMultithread')
                with log.open('a') as f:
                    f.write(f'[1] HAVOKMT reset: requested={enabled}\n')
                    if enabled:
                        f.write('[1] HAVOKMT 4 worker threads process the physics task queue\n')
                    f.write('[2] LIVEPERF ready\n')

            def sample(out, warm, cpu, stacks, interval, marks, monitor, **_):
                samples.append(drive.pack_content(self.game, 'HavokMultithread'))
                marks['windows'] = {}

            enter(self.game, 'running', state['gate'])
            with patch.object(drive, 'rows', return_value=rows), patch.object(drive, 'command', enter), \
                    patch.object(drive, 'replace_placed', reload_ini), patch.object(perfrun, '_sample', sample):
                perfrun.run_legs(self.game, opts['legs'], [None]*4, [0]*4, [1]*4, ['']*4, legmarks, [[]]*4, state, opts)
            self.assertEqual(samples, [1, 0, 0, 1], legmarks)
            self.assertEqual(len(rows), 4)
            self.assertTrue(drive.restore_placed(self.game))

    crew_dll = 'EDF6VehicleCrew.dll'
    turret_dll = 'EDF6AutoTurret.dll'

    def plugin_pair(self, name, built, installed):
        folder = self.root / 'build' / 'Mods' / 'Plugins'
        folder.mkdir(parents=True, exist_ok=True)
        if built is not None:
            (folder / name).write_bytes(built)
        if installed is not None:
            (self.plugins / name).write_bytes(installed)

    def test_run_refuses_an_installed_old_build(self):
        self.plugin_pair(self.crew_dll, b'current', b'old')
        self.plugin_pair(self.turret_dll, b'same', b'same')
        before = {p.name: p.read_bytes() for p in self.plugins.iterdir()}
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run') as run, self.assertRaises(SystemExit) as error:
            drive.main(['run', 'RM015'])
        run.assert_not_called()
        self.assertEqual({p.name: p.read_bytes() for p in self.plugins.iterdir()}, before)
        for payload in (b'current', b'old'):
            self.assertIn(hashlib.sha256(payload).hexdigest()[:12], str(error.exception))
        self.assertIn(f'--place build/Mods/Plugins/{self.crew_dll}=Plugins/{self.crew_dll}', str(error.exception))
        self.assertIn('--installed', str(error.exception))
        self.assertNotIn(self.turret_dll, str(error.exception))

    def test_run_takes_the_same_build(self):
        self.plugin_pair(self.crew_dll, b'a', b'a')
        self.plugin_pair(self.turret_dll, b'b', b'b')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run', return_value=0) as run:
            self.assertEqual(drive.main(['run']), 0)
        run.assert_called_once()

    def test_run_no_build(self):
        self.plugin_pair(self.crew_dll, None, b'old')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run') as run, self.assertRaisesRegex(SystemExit, 'build first') as error:
            drive.main(['run', 'RM015'])
        run.assert_not_called()
        self.assertIn(self.turret_dll, str(error.exception))  # absent on both sides is not a matching build

    def test_run_placed_build(self):
        self.plugin_pair(self.crew_dll, b'a', b'old')
        self.plugin_pair(self.turret_dll, b'b', b'b')
        place = r'x.dll=plugins\EDF6VehicleCrew.dll'
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run', return_value=0) as run:
            self.assertEqual(drive.command_main(['run', 'RM015', '--place', place]), 0)
        run.assert_called_once()
        self.assertEqual(run.call_args.kwargs['place'], (place,))

    def test_run_placed_one_other_differs(self):
        self.plugin_pair(self.crew_dll, b'a', b'old')
        self.plugin_pair(self.turret_dll, b'b', b'older')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run') as run, self.assertRaises(SystemExit) as error:
            drive.command_main(['run', '--place', f'{self.turret_dll}=Plugins/{self.crew_dll}'])
        run.assert_not_called()
        self.assertIn(self.turret_dll, str(error.exception))
        self.assertNotIn(self.crew_dll, str(error.exception))

    def test_run_installed_is_explicit(self):
        self.plugin_pair(self.crew_dll, b'built', b'installed')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run', return_value=0) as run, redirect_stdout(io.StringIO()) as log:
            self.assertEqual(drive.main(['run', '--installed', '--place', 'X=OBJECT/X']), 0)
        run.assert_called_once()
        self.assertNotIn('installed', run.call_args.kwargs)
        self.assertEqual(run.call_args.kwargs['place'], ('X=OBJECT/X',))
        self.assertIn(hashlib.sha256(b'installed').hexdigest()[:12], log.getvalue())
        self.assertIn(self.turret_dll + ' missing', log.getvalue())

    def test_run_installed_with_place(self):
        for name in (self.crew_dll, self.turret_dll):
            with self.subTest(name), patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                    patch.object(drive, 'run') as run, self.assertRaisesRegex(SystemExit, '--installed.*--place'):
                drive.command_main(['run', '--installed', '--place', 'X=plugins/./' + name.lower()])
            run.assert_not_called()

    def test_run_refusal_restores_the_mounted_profile(self):
        import allforces_launch
        self.plugin_pair(self.crew_dll, b'outside', b'outside')
        self.plugin_pair(self.turret_dll, b'turret', b'turret')
        isolated = Path(self.game, 'Mods-AllForces', 'Plugins')
        isolated.mkdir(parents=True)
        (isolated / self.crew_dll).write_bytes(b'inside')
        (isolated / self.turret_dll).write_bytes(b'turret')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
                patch.object(drive, 'run') as run, self.assertRaises(SystemExit) as error:
            drive.main(['run', 'RM015'])
        run.assert_not_called()
        self.assertIn(hashlib.sha256(b'inside').hexdigest()[:12], str(error.exception))
        self.assertFalse(allforces_launch.is_mounted(self.game))
        self.assertEqual((self.plugins / self.crew_dll).read_bytes(), b'outside')
        self.assertEqual((isolated / self.crew_dll).read_bytes(), b'inside')

    def test_programmatic_run_is_not_checked(self):
        self.plugin_pair(self.crew_dll, b'new', b'old')
        with patch.object(drive, 'launch', side_effect=drive.gamelaunch.LaunchFailed('simulated')) as launch:
            drive.run(self.game, 'RM015', 1, 0, None, calls=0)
        launch.assert_called_once()
        self.assertEqual((self.plugins / self.crew_dll).read_bytes(), b'old')
        self.assertFalse(drive.anything_left(self.game))

    def test_run_mount_and_restore_profiles(self):
        import allforces_launch
        af = Path(self.game, 'Mods-AllForces', 'Plugins')
        af.mkdir(parents=True)
        (af / 'EDF6VehicleCrew.dll').write_bytes(b'crew')
        def mounted(*args, **kwargs):
            self.assertTrue(allforces_launch.is_mounted(self.game))
            self.assertEqual((self.plugins / 'EDF6VehicleCrew.dll').read_bytes(), b'crew')
            return 0
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), patch.object(drive, 'run', mounted):
            self.assertEqual(drive.command_main(['run', 'RM015', '--installed']), 0)
            self.assertFalse(allforces_launch.is_mounted(self.game))
            with drive.test_mount(self.game):
                self.assertEqual(drive.command_main(['run', 'RM015', '--installed']), 0)
                self.assertTrue(allforces_launch.is_mounted(self.game))

    def test_restore_selects_only_profile_with_work(self):
        af = Path(self.game, 'Mods-AllForces', 'Plugins')
        af.mkdir(parents=True)
        (af / 'EDF6VehicleCrew.dll').write_bytes(b'crew')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game):
            drive.install(self.game)
            with patch.object(drive, 'test_mount', side_effect=AssertionError('wrong profile')):
                self.assertEqual(drive.command_main(['restore']), 0)
            self.assertFalse(drive.anything_left(self.game))
            with drive.test_mount(self.game):
                drive.install(self.game)
            self.assertEqual(drive.command_main(['restore']), 0)
            self.assertFalse((af / (drive.NAME + '.session.json')).exists())

    def test_restore_unmounts_only_what_a_dead_process_mounted(self):
        import allforces_launch
        af = Path(self.game, 'Mods-AllForces', 'Plugins')
        af.mkdir(parents=True)
        (af / 'EDF6VehicleCrew.dll').write_bytes(b'crew')
        own = self.plugins / 'owner.dll'
        own.write_bytes(b'owner')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), redirect_stdout(io.StringIO()):
            allforces_launch.mount(self.game, for_game=True)
            drive.install(self.game)
            self.assertEqual(drive.command_main(['restore']), 0)    # this process has it mounted: it is alive
            self.assertTrue(allforces_launch.is_mounted(self.game))
            drive.install(self.game)
            with patch.object(allforces_launch, 'processes', return_value=[]):
                self.assertEqual(drive.command_main(['restore']), 0)
        self.assertFalse(allforces_launch.is_mounted(self.game))
        self.assertEqual(own.read_bytes(), b'owner')
        self.assertTrue((af / 'EDF6VehicleCrew.dll').is_file())

    def test_restore_conflicting_profiles(self):
        af = Path(self.game, 'Mods-AllForces', 'Plugins')
        af.mkdir(parents=True)
        (af / 'EDF6VehicleCrew.dll').write_bytes(b'crew')
        with drive.test_mount(self.game):
            drive.install(self.game)
        drive.place_file(self.game, 'Plugins/new.dll', b'test')
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), redirect_stdout(io.StringIO()) as out:
            self.assertEqual(drive.command_main(['restore']), 1)
        for directory in (self.plugins, af):
            self.assertIn(str(directory), out.getvalue())
        self.assertTrue((af / (drive.NAME + '.session.json')).exists())
        self.assertEqual((self.plugins / 'new.dll').read_bytes(), b'test')
        self.assertTrue(drive.anything_left(self.game))

    def test_live_isolated_mount(self):
        import allforces_launch
        af = Path(self.game, 'Mods-AllForces', 'Plugins')
        af.mkdir(parents=True)
        (af / 'EDF6VehicleCrew.dll').write_bytes(b'crew')
        (self.plugins / 'other.dll').write_bytes(b'other')
        with self.assertRaises(ValueError), drive.test_mount(self.game):
            self.assertEqual((self.plugins / 'EDF6VehicleCrew.dll').read_bytes(), b'crew')
            raise ValueError('bad edit')
        self.assertFalse(allforces_launch.is_mounted(self.game))
        self.assertEqual((af / 'EDF6VehicleCrew.dll').read_bytes(), b'crew')
        self.assertEqual((self.plugins / 'other.dll').read_bytes(), b'other')

    def test_install_preserves_each_existing_file(self):
        for ext in drive.SESSION_EXTS:
            with self.subTest(ext=ext):
                self.path(ext).write_bytes(b'user content')
                with self.assertRaises(RuntimeError):
                    drive.install(self.game)
                self.assertEqual(self.path(ext).read_bytes(), b'user content')
                self.assertFalse(self.path('.session.json').exists())
                self.path(ext).unlink()

    def test_uninstall_requires_ownership(self):
        self.path('.dll').write_bytes(b'user plugin')
        with self.assertRaises(RuntimeError):
            drive.uninstall(self.game)
        self.assertEqual(self.path('.dll').read_bytes(), b'user plugin')

    def test_owned_session_cleans_generated_files(self):
        drive.install(self.game)
        for ext in drive.SESSION_EXTS[1:]:
            self.path(ext).write_text('generated')
        drive.uninstall(self.game)
        self.assertEqual(list(self.plugins.iterdir()), [])

    @contextmanager
    def partial_binary_write(self, *, backup=False):
        class PartialWriter:
            def __init__(self, f):
                self.f = f

            def __enter__(self):
                return self

            def __exit__(self, *args):
                self.f.close()

            def write(self, data):
                self.f.write(data[:2])
                raise OSError('disk full')

        real_open = builtins.open
        folder = Path(drive.placed_dir(self.game)) / 'originals' if backup else self.plugins

        def fail_write(path, mode='r', *args, **kwargs):
            f = real_open(path, mode, *args, **kwargs)
            if mode in ('xb', 'wb') and Path(path).parent == folder:
                return PartialWriter(f)
            return f

        with patch.object(builtins, 'open', fail_write):
            yield

    def test_failed_dll_write_removes_only_our_partial_file(self):
        with self.partial_binary_write():
            with self.assertRaisesRegex(OSError, 'disk full'):
                drive.install(self.game)
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_exclusive_create_race_preserves_other_file(self):
        real_open = builtins.open

        def race(path, mode='r', *args, **kwargs):
            if mode == 'xb':
                self.path('.dll').write_bytes(b'other installer')
            return real_open(path, mode, *args, **kwargs)

        with patch('builtins.open', side_effect=race):
            with self.assertRaises(FileExistsError):
                drive.install(self.game)
        self.assertEqual(self.path('.dll').read_bytes(), b'other installer')
        self.assertFalse(self.path('.session.json').exists())

    def test_early_game_exit_is_failure_and_cleans_up(self):
        with patch.object(drive, 'launch', return_value=self.child(7)), patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive.time, 'time', side_effect=[0, 1]), patch.object(drive, 'command') as command:
            self.assertEqual(drive.run(self.game, 'RM015', 1, 45, None), 1)
        command.assert_called_once_with(self.game, 'mission RM015 1')
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_run_defaults_to_the_test_range_pack(self):
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
             patch.object(drive, 'run', return_value=0) as run:
            self.assertEqual(drive.main(['run', '--installed']), 0)
        none = {'extra': (), 'loadout': None, 'shots': None, 'keys': (), 'place': (), 'ini': (), 'hq': False, 'every': 15.0, 'audible': False}
        run.assert_called_once_with(self.game, 'range', 1, 45, None, **none)
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
             patch.object(drive, 'run', return_value=0) as run:
            self.assertEqual(drive.main(['run', 'RM015', '2', '--installed']), 0)
        run.assert_called_once_with(self.game, 'RM015', 2, 45, None, **none)

    def audio_run(self, *said, audible=False):
        """A run that goes well but for what the plugin logged about the sound: its code, what it printed, whether the
        plugin was told to play."""
        told = []

        def launch(game):
            told.append(self.path('.audible').exists())
            self.path('.log').write_text(''.join(f'[ 1.0 s] {row}\n' for row in said))
            self.pids.return_value = [7]
            return self.child(7, 1, 2)

        def command(game, text, gate=None):
            if text == 'quit':
                self.pids.return_value = []

        out = io.StringIO()
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive, 'command', side_effect=command), redirect_stdout(out):
            rc = drive.run(self.game, 'RM015', 1, 0, None, audible=audible)
        self.assertEqual(list(self.plugins.iterdir()), [])
        return rc, out.getvalue(), told

    def test_a_run_is_silent_and_shows_it(self):
        good = SILENT
        rc, out, told = self.audio_run(drive.MUTED + '0.000 sessions=1 reads=1 packets=0', good)
        self.assertEqual((rc, told), (0, [False]))
        self.assertIn('audio: silent throughout', out)
        for said in ((), (good, 'AUDIO LEAK peak=1.000e-06: sound got past the mute, the game is ended'),
                     ('AUDIO mute FAILED: no default audio output',), (drive.MUTED + '0.001 sessions=1 reads=9 packets=9', good),
                     (drive.MUTED + '0.000 sessions=0 reads=0 packets=9',), (drive.MUTED + '0.000 sessions=1 reads=9 packets=0',)):
            with self.subTest(said=said):
                rc, out, _ = self.audio_run(*said)
                self.assertEqual(rc, 1)
                self.assertIn('AUDIO FAIL', out)

    def test_audible_is_asked_for(self):
        rc, _, told = self.audio_run('AUDIO audible: asked for with --audible', audible=True)
        self.assertEqual((rc, told), (0, [True]))
        self.assertTrue(drive.run_options(['--audible', '--cmd', 'mem'])[1]['audible'])
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game):
            for argv, plays in ((['install'], False), (['install', '--audible'], True)):
                self.assertEqual(drive.main(argv), 0)
                self.assertEqual(self.path('.audible').exists(), plays)
                self.assertEqual(drive.main(['uninstall']), 0)
                self.assertEqual(list(self.plugins.iterdir()), [])
            drive.main(['install'])   # by hand, a launch that was heard
            self.path('.log').write_text('[ 1.0 s] AUDIO LEAK peak=1.000e-06\n')
            self.assertEqual(drive.main(['uninstall']), 1)
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_every_script_hands_audible_on(self):
        with use_test_drive():
            import perfrun
            import smokecap_run
            for argv, plays in ((['M001', '--dll', 'installed'], False), (['M001', '--dll', 'installed', '--audible'], True)):
                self.assertEqual(perfrun.options(argv)[1]['audible'], plays)
            self.assertEqual(smokecap_run.options([])[3], False)
            self.assertEqual(smokecap_run.options(['range:1', '--audible']), ('range:1', 480, [], True))
        root = Path(__file__).resolve().parents[2]
        for name, calls in (('tests/autopilot/live.py', 1), ('tests/autopilot/smokecap_run.py', 1),
                            ('tests/autopilot/gunpunch_run.py', 1), ('tools/combined_bench.py', 1),
                            ('tools/perfrun.py', 2)):
            tree = ast.parse((root / name).read_text(encoding='utf-8'))
            runs = [c for c in ast.walk(tree) if isinstance(c, ast.Call) and ast.unparse(c.func) == 'drive.run']
            self.assertEqual(len(runs), calls, name)
            for c in runs:
                self.assertIn(next((ast.unparse(k.value) for k in c.keywords if k.arg == 'audible'), None),
                              ('args.audible', 'audible', "opts['audible']"), name)

    def test_a_plugin_from_before_the_mute_is_not_installed(self):
        old = self.root / 'old.dll'
        old.write_bytes(b'plays')
        with self.assertRaisesRegex(RuntimeError, 'before the test runs were muted'):
            drive.install(self.game, str(old))
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_run_options_after_the_positional_ones(self):
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
             patch.object(drive, 'run', return_value=0) as run:
            self.assertEqual(drive.main(['run', 'RM015', '1', '90', 'out.log', '--cmd', 'probe airdrop',
                                         '--loadout', 'x.ini', '--cmd', 'mem', '--shots', 'shots',
                                         '--key', '57@25:5000', '--key', 'enter@30', '--installed']), 0)
        run.assert_called_once_with(self.game, 'RM015', 1, 90, 'out.log', extra=('probe airdrop', 'mem'),
                                    loadout='x.ini', shots='shots', keys=(('57', 25.0, 5000), ('enter', 30.0, 1000)),
                                    place=(), ini=(), hq=False, every=15.0, audible=False)
        self.assertEqual(drive.run_options(['--every', '1.5'])[1]['every'], 1.5)
        with self.assertRaises(SystemExit):
            drive.run_options(['--every', '0'])
        with self.assertRaises(SystemExit):
            drive.run_options(['--key', '57'])
        with self.assertRaises(SystemExit):
            drive.run_options(['--cmd'])

    def test_cycle_options(self):
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), \
             patch.object(drive, 'run', return_value=0) as run:
            self.assertEqual(drive.main(['run', 'RM015', '1', '1800', '--cycle', '20', '--ini', 'HavokMultithread=1',
                                         '--cycle-stay', '30', '--cycle-reboot', '--installed']), 0)
        run.assert_called_once_with(self.game, 'RM015', 1, 1800, None, extra=(), loadout=None, shots=None, keys=(),
                                    place=(), ini=('HavokMultithread=1',), hq=False, every=15.0,
                                    audible=False, cycle=(20, 30.0, True))
        self.assertEqual(drive.run_options(['--cycle', '5'])[1]['cycle'], (5, 20.0, False))
        self.assertNotIn('cycle', drive.run_options([])[1])
        for bad in (['--cycle', '0'], ['--cycle', 'x'], ['--cycle', '10001'], ['--cycle'],
                    ['--cycle', '3', '--cycle-stay', '0'], ['--cycle', '3', '--cycle-stay', 'x'],
                    ['--cycle-stay', '30'], ['--cycle-reboot'], ['--cycle', '3', '--hq']):
            with self.assertRaises(SystemExit, msg=bad):
                drive.run_options(bad)

    def test_hq_adds_no_setting(self):
        self.assertEqual(drive.run_options(['--hq'])[1]['ini'], ())
        self.assertEqual(drive.run_options(['--hq', '--ini', 'A=1'])[1]['ini'], ('A=1',))

    def test_cycle_retry_count(self):
        rows = [' CYCLE 0/1 entered', ' CYCLE 1/1 MissionMgr::End(RETRY)', ' CYCLE 1/1 entered']
        self.assertIn('left 1 of 1, entered 2', drive.cycle_report(rows, 1, 'done'))
        self.assertIn('left 1 of 1, entered 2', drive.cycle_report(rows + [' CYCLE 1/1 left'], 1, 'done'))

    def test_cycle_retry(self):
        _, options = drive.run_options(['--cycle','6','--cycle-retry'])
        self.assertEqual(drive.cycle_command(*options['cycle']), 'cycle 6 20 retry')
        for args in (['--cycle-retry'], ['--cycle','6','--cycle-retry','--cycle-reboot']):
            with self.assertRaises(SystemExit):
                drive.run_options(args)

    def test_cycle_command_text(self):
        self.assertEqual(drive.cycle_command(20, 20.0, False), 'cycle 20 20')
        self.assertEqual(drive.cycle_command(2, 45.5, True), 'cycle 2 45.5 reboot')

    def test_next_command_text_and_outcome(self):
        # tests/autopilot/autopilot.cpp AskNext: next MISSION [DIFFICULTY] [reboot]
        self.assertEqual(drive.next_command('range', 1), 'next range 1')
        self.assertEqual(drive.next_command('M001', 3, True), 'next M001 3 reboot')
        log = ['[  70.0 s] NEXT armed: M001, difficulty 3, back in by HQMain',
               '[  70.5 s] CYCLE 1/1 leaving: MissionMgr::End(ABORT), as the pause menu\'s withdraw, after 0.0 s',
               '[  71.0 s] CYCLE 1/1 left: Result_Offline skipped (no result screen, nothing saved) -> HQMain (the next '
               'mission)']
        self.assertIsNone(drive.next_outcome(log, 1))
        entered = log + ['[ 100.0 s] CYCLE 1/1 entered: the mission runs (row 1)',
                         '[ 100.0 s] NEXT 1 entered: the mission runs (row 1, difficulty 3, mode 0, content id 0)']
        self.assertEqual(drive.next_outcome(entered, 1), 'entered')
        self.assertIsNone(drive.next_outcome(entered, 2))   # the launch's second next: not this row
        self.assertEqual(drive.next_outcome(['[ 1.0 s] NEXT refused: a cycle or a next is already running'], 1), 'failed')
        self.assertEqual(drive.next_outcome(log + ['[ 80.0 s] CYCLE failed: the script went back to the title'], 1),
                         'failed')

    def test_cycle_outcome_and_report_from_the_plugins_rows(self):
        log = ['[   1.0 s] CYCLE armed: leave and enter again 2 times, 20.0 s in each mission, back in by PlayMission_Offline',
               '[  40.0 s] CYCLE 0/2 entered: the mission runs (row 13)',
               '[  60.0 s] CYCLE 1/2 leaving: MissionMgr::End(ABORT), as the pause menu\'s withdraw, after 20.0 s',
               '[  61.0 s] CYCLE 1/2 left: Result_Offline skipped (no result screen, nothing saved) -> PlayMission_Offline',
               '[  90.0 s] CYCLE 1/2 entered: the mission runs (row 13)']
        self.assertIsNone(drive.cycle_outcome(log))
        self.assertEqual(drive.cycle_report(log, 2, None), 'cycle NOT finished in time: left 1 of 2, entered 2 '
                                                           '(the first mission included)')
        done = log + ['[ 111.0 s] CYCLE 2/2 left: Result_Offline skipped (no result screen, nothing saved) -> PlayMission_Offline',
                      '[ 140.0 s] CYCLE 2/2 entered: the mission runs (row 13)',
                      '[ 140.0 s] CYCLE done: left and entered again 2 times']
        self.assertEqual(drive.cycle_outcome(done), 'done')
        self.assertEqual(drive.cycle_report(done, 2, 'done'), 'cycle done: left 2 of 2, entered 3 (the first mission included)')
        self.assertEqual(drive.cycle_outcome(log + ['[ 70.0 s] CYCLE failed: the script went back to the title (1/2 left)']),
                         'failed')
        self.assertEqual(drive.cycle_outcome(['[ 1.0 s] CYCLE refused: a cycle is already running']), 'failed')

    def cycle_run(self, later: list[str], seconds: int = 600, place: tuple[str, ...] = (), on_launch=None):
        """drive.run with --cycle 3 on a fake clock: the plugin's log is `later` from 30 s into the mission on; the game
        runs from the launch until quit is asked. (return code, commands sent, when quit was asked in s from the mission's start)"""
        clock = [1000.0]
        sent: list[str] = []
        quit_at: list[float] = []

        def command(_game, text):
            sent.append(text)
            if text == 'quit':
                quit_at.append(clock[0] - 1000.0)

        def sleep(s):
            clock[0] += s

        def log(_game):
            return [SILENT, *later] if clock[0] >= 1030.0 else ['[   1.0 s] CYCLE armed: leave and enter again 3 times']
        launched: list[bool] = []
        self.pids.side_effect = lambda: [42] if launched and not quit_at else []
        def launch(*_):
            launched.append(True)
            if on_launch:
                on_launch()
            return self.child(42, 1, 2)
        with patch.object(drive, 'launch', side_effect=launch),              patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive, 'command', side_effect=command), patch.object(drive, 'rows', side_effect=log), \
             patch.object(drive.time, 'time', side_effect=lambda: clock[0]), \
             patch.object(drive.time, 'sleep', side_effect=sleep):
            rc = drive.run(self.game, 'RM015', 1, seconds, None, cycle=(3, 20.0, False), place=place)
        return rc, sent, quit_at[0] if quit_at else None

    def test_cycle_run_quits_once_done(self):
        rc, sent, quit_at = self.cycle_run(['[ 300.0 s] CYCLE done: left and entered again 3 times'])
        self.assertEqual(rc, 0)
        self.assertEqual(sent[0], 'mission RM015 1\ncycle 3 20')
        self.assertLess(quit_at, 40)   # as soon as it is done, not at the deadline
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_cycle_run_fails_on_a_failed_cycle_or_the_deadline(self):
        rc, _, quit_at = self.cycle_run(['[ 300.0 s] CYCLE failed: the script went back to the title (1/3 left)'])
        self.assertEqual(rc, 1)
        self.assertLess(quit_at, 40)
        rc, _, quit_at = self.cycle_run(['[ 300.0 s] CYCLE 1/3 left: ...'], seconds=120)
        self.assertEqual(rc, 1)
        self.assertGreaterEqual(quit_at, 120)

    def test_extra_commands_go_with_the_mission(self):
        with patch.object(drive, 'launch'), patch.object(drive, 'wait_for', return_value=False), \
             patch.object(drive, 'command') as command:
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, extra=('probe airdrop',)), 1)
        command.assert_called_once_with(self.game, 'mission RM015 1\nprobe airdrop')

    def test_loadout_is_placed_for_the_run_and_removed_after(self):
        source = self.root / 'load.ini'
        source.write_bytes(b'[Loadout]\nEnabled=1\n')
        seen = []
        def launch(*_):
            seen.append((self.plugins / drive.LOADOUT).read_bytes())
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False):
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, loadout=str(source)), 1)
        self.assertEqual(seen, [b'[Loadout]\nEnabled=1\n'])
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_existing_loadout_is_never_overwritten(self):
        (self.plugins / drive.LOADOUT).write_bytes(b'the test range')
        source = self.root / 'load.ini'
        source.write_bytes(b'ours')
        with patch.object(drive, 'launch') as launch:
            with self.assertRaises(FileExistsError):
                drive.run(self.game, 'RM015', 1, 0, None, loadout=str(source))
        launch.assert_not_called()
        self.assertEqual((self.plugins / drive.LOADOUT).read_bytes(), b'the test range')
        self.assertEqual([p.name for p in self.plugins.iterdir()], [drive.LOADOUT])

    def test_calls_default_collects_after_restore(self):
        ini = self.plugins / 'EDF6VehicleCrew.ini'
        original = b'\xef\xbb\xbf[VehicleCrew]\r\nEnabled=1\r\n'
        ini.write_bytes(original)
        session = 'abcdef0123456789'
        record = self.plugins / drive.records.FOLDER / f'calls-{session}-00.json'
        payload = json.dumps(dict(session=session, segment=0, health=dict(vptrLost=1, lost=[], droppedCalls=3)))

        def launch(game):
            self.assertEqual(ini.read_bytes(), original + b'CommandHintShown=1\r\nD3DCalls=1\r\n')
            record.parent.mkdir()
            record.write_text(payload, encoding='utf-8')
            self.path('.log').write_text(SILENT)
            self.pids.return_value = [7]
            return self.child(7, 1, 2)

        def command(game, text, gate=None):
            if text == 'quit':
                self.pids.return_value = []

        output = io.StringIO()
        out = self.root / 'tmp' / 'd3d-calls'

        def submit(files):
            self.assertEqual(self.pids.return_value, [])
            self.assertEqual(ini.read_bytes(), original)
            self.assertFalse(self.path('.dll').exists())
            self.assertEqual(files, [str(out / session / record.name)])
            return False

        self.submit.side_effect = submit
        with patch.object(drive, 'launch', launch), patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive, 'command', command), redirect_stdout(output):
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None), 0)
        self.submit.assert_called_once()
        self.assertEqual(ini.read_bytes(), original)
        self.assertEqual(list(self.plugins.iterdir()), [ini])
        self.assertEqual((out / session / record.name).read_text(encoding='utf-8'), payload)
        self.assertIn(f'1 files, 1 segments, {out}, vptrLost=1, overflow=3', output.getvalue())

    def test_calls_upload_switch_is_independent(self):
        (self.plugins / 'EDF6VehicleCrew.ini').write_bytes(b'[VehicleCrew]\n')
        self.assertIs(drive.run_options(['--no-calls-upload'])[1]['calls_upload'], False)

        def session(*args, **kwargs):
            args[5][0] = args[6][0] = True
            return 7

        files = ['calls-abcdef0123456789-00.json']
        with patch.object(drive, '_session', side_effect=session), \
             patch.object(drive.records, 'collect', return_value=files) as collect, \
             patch.object(drive.records, 'summary', return_value='collected'), redirect_stdout(io.StringIO()):
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, calls_upload=False), 7)
            os.environ['EDF6_D3D_CALLS_UPLOAD'] = '0'
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None), 7)
            self.assertEqual(collect.call_count, 2)
            self.submit.assert_not_called()
            self.submit.side_effect = None
            self.submit.return_value = False
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, calls_upload=True), 7)
            self.submit.assert_called_once_with(files)

    def test_calls_off_or_missing_ini(self):
        out = str(self.root / 'out')
        self.assertEqual(drive.run_options(['--calls', '2', '--calls-out', out])[1]['calls'], 2)
        self.assertEqual(drive.run_options(['--calls-out', out])[1]['calls_out'], out)
        with self.assertRaises(SystemExit):
            drive.run_options(['--calls', '3'])
        for options in ({'calls': 0}, {}, {'ini': ('d3DCalls=2',)}):
            output = io.StringIO()
            with patch.object(drive, 'launch', return_value=None), patch.object(drive, 'wait_for', return_value=False), \
                 patch.object(drive, 'place_file') as place, patch.object(drive.records, 'collect') as collect, \
                 redirect_stdout(output):
                self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, calls_out=out, **options), 1)
            place.assert_not_called()
            collect.assert_not_called()
            self.assertEqual('D3D11 calls: no EDF6VehicleCrew.ini, not recorded' in output.getvalue(),
                             options.get('calls') != 0)

    def test_calls_off_overrides_the_installed_ini(self):
        ini = self.plugins / 'EDF6VehicleCrew.ini'
        raw = b'[VehicleCrew]\nD3DCalls=2\n'
        ini.write_bytes(raw)
        for failure, options in ((None, {'calls': 0}), (OSError('locked'), {'ini': ('D3DCalls=1',)})):
            with patch.object(drive.records, 'existing', side_effect=failure), patch.object(drive.records, 'collect') as collect, \
                 patch.object(drive, 'launch', side_effect=lambda game: self.assertEqual(
                     ini.read_bytes(), b'[VehicleCrew]\nD3DCalls=0\nCommandHintShown=1\n')) as launch, \
                 patch.object(drive, 'wait_for', return_value=False), redirect_stdout(io.StringIO()):
                drive.run(self.game, 'RM015', 1, 0, None, **options)
            launch.assert_called_once()
            collect.assert_not_called()
            self.assertEqual(ini.read_bytes(), raw)

    def test_calls_leave_a_placed_ini_alone(self):
        ini = self.plugins / 'EDF6VehicleCrew.ini'
        ini.write_bytes(b'installed')
        own = self.root / 'own.ini'
        own.write_bytes(b'[VehicleCrew]\nOwn=1\n')
        for calls in (None, 0):
            with patch.object(drive, 'launch', side_effect=lambda game: self.assertEqual(ini.read_bytes(), own.read_bytes())) as launch, \
                 patch.object(drive, 'wait_for', return_value=False), redirect_stdout(io.StringIO()):
                drive.run(self.game, 'RM015', 1, 0, None, place=(f'{own}=Plugins/EDF6VehicleCrew.ini',), calls=calls)
            launch.assert_called_once()
            self.assertEqual(ini.read_bytes(), b'installed')

    def test_calls_preview_matches_launch(self):
        with use_test_drive():
            import live
        ini = self.plugins / 'EDF6VehicleCrew.ini'
        raw = b'[VehicleCrew]\nEnabled=1\n'
        ini.write_bytes(raw)
        with patch.dict(os.environ, EDF6_RENDER_COVERAGE='120', EDF6_D3D_CALLS='2'):
            for settings in (live.settings({'ini': {}}), ('Debug=1', 'StreamWorldProps=1')):
                expected = drive.ini_text_with(raw, settings)
                self.assertIn(b'D3DCalls=2\n', expected)
                with patch.object(drive, 'launch', side_effect=lambda game: self.assertEqual(ini.read_bytes(), expected)), \
                     patch.object(drive, 'wait_for', return_value=False):
                    drive.run(self.game, 'RM015', 1, 0, None, ini=settings, calls_out=str(self.root / 'records'))
            self.assertNotIn(b'D3DCalls', drive.ini_with(self.game, live.settings({'ini': {}})))
            self.assertEqual(ini.read_bytes(), raw)

    def test_calls_leave_session_result_intact(self):
        (self.plugins / 'EDF6VehicleCrew.ini').write_bytes(b'[VehicleCrew]\n')
        out = str(self.root / 'out')

        def session(*args, **kwargs):
            args[5][0] = args[6][0] = True
            return 0

        output = io.StringIO()
        with patch.object(drive, '_session', side_effect=session) as run, \
             patch.object(drive.records, 'collect', side_effect=OSError('full')) as collect, redirect_stdout(output):
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, calls_out=out), 0)
            collect.assert_called_once_with(str(self.plugins), set(), out)
            self.assertIn('full', output.getvalue())
            run.side_effect = RuntimeError('session error')
            with self.assertRaisesRegex(RuntimeError, 'session error'):
                drive.run(self.game, 'RM015', 1, 0, None, calls_out=out)
            self.assertEqual(collect.call_count, 2)
            collect.reset_mock()
            self.pids.return_value = [7]
            run.side_effect = session
            drive.run(self.game, 'RM015', 1, 0, None, calls_out=out)
            collect.assert_not_called()
            self.assertIn('records left in the game directory', output.getvalue())

    def test_plugin_written_matches_the_plugin(self):
        path = Path(__file__).parents[1] / 'data' / 'plugin_ini_rewrite.json'
        cases = json.loads(path.read_text(encoding='utf-8'))
        self.assertGreaterEqual(len(cases), 11)
        for row in cases:
            with self.subTest(row['name']):
                before = bytes.fromhex(row['before_hex'])
                expected = hashlib.sha256(bytes.fromhex(row['after_hex'])).hexdigest()
                for dest in (self.crew_ini, r'Plugins\EDF6VehicleCrew.ini', self.crew_ini.lower()):
                    self.assertEqual(drive.plugin_written(dest, before), expected)
                for dest in ('EDF6VehicleCrew.ini', 'Plugins/Other.ini', 'Map/Plugins/EDF6VehicleCrew.ini'):
                    self.assertIsNone(drive.plugin_written(dest, before))
        for prefix in (b'\xff\xfe', b'\xfe\xff', b'\xfeX'):
            self.assertIsNone(drive.plugin_written(self.crew_ini, prefix + b'[VehicleCrew]'))

    crew_ini = 'Plugins/EDF6VehicleCrew.ini'
    original_ini = b'[VehicleCrew]\r\nCommandHintShown=0\r\nX=1\r\n'
    staged_ini = original_ini.replace(b'X=1', b'X=2')
    hinted_ini = staged_ini.replace(b'Shown=0', b'Shown=1')

    def hint_placement(self, original=True):
        path = self.plugins / 'EDF6VehicleCrew.ini'
        if original:
            path.write_bytes(self.original_ini)
            os.utime(path, (1623456789, 1623456789))
        drive.place_file(self.game, self.crew_ini, self.staged_ini)
        path.write_bytes(self.hinted_ini)
        return path

    def test_ini_the_plugin_wrote_is_restored(self):
        path = self.hint_placement()
        with redirect_stdout(io.StringIO()) as log:
            self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), self.original_ini)
        self.assertEqual(path.stat().st_mtime_ns, 1623456789 * 10**9)
        self.assertIn('CommandHintShown', log.getvalue())
        self.assertFalse(Path(drive.placed_dir(self.game)).exists())

    def test_session_restores_after_explicit_hint_reset(self):
        path = self.plugins / 'EDF6VehicleCrew.ini'
        path.write_bytes(self.original_ini)

        def load(_):
            staged = path.read_bytes()
            self.assertIn(b'CommandHintShown=0', staged)
            path.write_bytes(staged.replace(b'Shown=0', b'Shown=1'))
            raise drive.gamelaunch.LaunchFailed('simulated end')

        with patch.object(drive, 'launch', side_effect=load) as launch:
            self.assertNotEqual(drive.run(self.game, 'RM015', 1, 0, None, ini=('CommandHintShown=0', 'X=2'), calls=0), 0)
            launch.assert_called_once()
        self.assertEqual(path.read_bytes(), self.original_ini)
        self.assertFalse(drive.anything_left(self.game))

    # The game saving into the run's temporary ini (整备's presets, ...) left the whole test ini with the player.
    player_ini = (b'\xef\xbb\xbf[VehicleCrew]\r\n; c\r\nCommandHintShown=1\r\nAutoSortiePrep=1\r\nSupportPreset_A=x\r\n'
                  b'SupportPreset_B=y\r\n\r\n[Other]\r\nX=1\r\n')

    def saved_during_run(self, *edits, settings=('AutoSortiePrep=0', 'PerfCombat=0')):
        path = self.plugins / 'EDF6VehicleCrew.ini'
        path.write_bytes(self.player_ini)
        drive.place_file(self.game, self.crew_ini, drive.ini_with(self.game, settings))
        raw = path.read_bytes()
        for key, value in edits:
            raw = drive.rewrite_key(raw, key, value)
        path.write_bytes(raw)
        return path

    def test_settings_saved_during_the_run_are_kept_without_the_tests(self):
        path = self.saved_during_run((b'SupportPreset_A', b'z'), (b'WeaponFavourites', b'1,2'), (b'SupportPreset_B', b''))
        with redirect_stdout(io.StringIO()):
            self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), self.player_ini.replace(b'A=x', b'A=z').replace(
            b'SupportPreset_B=y\r\n', b'WeaponFavourites=1,2\r\n'))
        self.assertFalse(Path(drive.placed_dir(self.game)).exists())

    def test_test_settings_saved_during_the_run_go(self):
        path = self.saved_during_run((b'CommandHintShown', b'0'))
        drive.restore_placed(self.game)
        self.assertEqual(path.read_bytes(), self.player_ini)
        self.assertFalse(drive.anything_left(self.game))

    def test_every_payload_of_the_run_counts(self):
        path = self.saved_during_run()
        drive.replace_placed(self.game, self.crew_ini, drive.edit_ini(self.player_ini, ('Other=7',)))
        path.write_bytes(drive.rewrite_key(drive.edit_ini(self.player_ini, ('AutoSortiePrep=0', 'Other=7')), b'SupportPreset_A', b'z'))
        drive.restore_placed(self.game)
        self.assertEqual(path.read_bytes(), self.player_ini.replace(b'A=x', b'A=z'))

    def test_more_than_settings_changed_is_left(self):
        path = self.saved_during_run((b'SupportPreset_A', b'z'))
        changed = path.read_bytes().replace(b'; c', b'; mine')
        path.write_bytes(changed)
        self.assertFalse(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), changed)

    def test_merge_cut_off_is_finished(self):
        path = self.saved_during_run((b'SupportPreset_A', b'z'))
        real = drive._write_manifest
        calls = []

        def cut(game, entries):   # the first write names the merged file, the second would say it is restored
            calls.append(1)
            if len(calls) == 2:
                raise OSError('killed')
            real(game, entries)

        with patch.object(drive, '_write_manifest', side_effect=cut), self.assertRaises(OSError):
            drive.restore_placed(self.game)
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), self.player_ini.replace(b'A=x', b'A=z'))

    def test_hint_no_original_ini(self):
        path = self.hint_placement(original=False)
        self.assertTrue(drive.restore_placed(self.game))
        self.assertFalse(path.exists())
        self.assertFalse(Path(drive.placed_dir(self.game)).exists())

    def check_other_write(self, changed, merged):
        path = self.hint_placement()
        path.write_bytes(changed)
        with self.assertRaisesRegex(RuntimeError, 'changed outside'):
            drive.replace_placed(self.game, self.crew_ini, b'other')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), merged)
        self.assertEqual(drive._manifest(self.game), [])

    def test_a_third_value_of_a_test_setting_is_kept(self):
        self.check_other_write(self.hinted_ini.replace(b'X=2', b'X=3'), self.original_ini.replace(b'X=1', b'X=3'))

    def test_ini_favourites_change_is_kept(self):
        self.check_other_write(self.staged_ini + b'WeaponFavourites=a\r\n', self.original_ini + b'WeaponFavourites=a\r\n')

    def test_ini_price_change_is_kept(self):
        self.check_other_write(self.hinted_ini + b'SupportPtScale=2\r\n', self.original_ini + b'SupportPtScale=2\r\n')

    def test_hint_written_then_replaced(self):
        path = self.hint_placement()
        new = self.staged_ini.replace(b'X=2', b'X=4')
        drive.replace_placed(self.game, self.crew_ini, new)
        self.assertEqual(path.read_bytes(), new)
        entry, = drive._manifest(self.game)
        self.assertFalse(any(k.startswith('previous_') for k in entry))
        path.write_bytes(new.replace(b'Shown=0', b'Shown=1'))
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), self.original_ini)

    def test_replace_interrupted_after_hint(self):
        write = drive.modfiles.atomic_write
        for swapped in (False, True):
            with self.subTest(swapped=swapped):
                path = self.hint_placement()

                def stop(dst, data, **kwargs):
                    if Path(dst) == path:
                        if swapped:
                            write(dst, data, **kwargs)
                            path.write_bytes(data.replace(b'Shown=0', b'Shown=1'))
                        raise KeyboardInterrupt
                    write(dst, data, **kwargs)

                with patch.object(drive.modfiles, 'atomic_write', stop), self.assertRaises(KeyboardInterrupt):
                    drive.replace_placed(self.game, self.crew_ini, self.staged_ini.replace(b'X=2', b'X=5'))
                self.assertTrue(drive.restore_placed(self.game))
                self.assertEqual(path.read_bytes(), self.original_ini)

    def test_old_manifest_without_plugin_digest(self):
        path = self.hint_placement()
        entry, = drive._manifest(self.game)
        entry.pop('plugin_sha256')
        entry.pop('ini_rest')
        drive._write_manifest(self.game, [entry])
        self.assertFalse(drive.restore_placed(self.game))
        self.assertEqual(path.read_bytes(), self.hinted_ini)
        self.assertEqual((Path(drive.placed_dir(self.game)) / entry['kept']).read_bytes(), self.original_ini)

    def test_missing_ini_is_not_an_unset_digest(self):
        path = self.hint_placement()
        path.unlink()
        with self.assertRaisesRegex(RuntimeError, 'changed outside'):
            drive.replace_placed(self.game, self.crew_ini, b'unrelated')
        self.assertFalse(drive.restore_placed(self.game))
        self.assertFalse(path.exists())
        self.assertTrue(drive._manifest(self.game))

    def test_placed_files_are_put_back_byte_for_byte(self):
        dll = self.plugins / 'EDF6VehicleCrew.dll'
        dll.write_bytes(b'installed plugin')
        ini = self.plugins / 'EDF6VehicleCrew.ini'
        ini.write_bytes(b'\xef\xbb\xbf; comment\r\n[VehicleCrew]\r\nEnabled=1\r\n')
        build = self.root / 'build.dll'
        build.write_bytes(b'our build')
        sgo = self.root / 'X.SGO'
        sgo.write_bytes(b'sgo')
        seen = []
        def launch(*_):
            seen.append((dll.read_bytes(), ini.read_bytes(), (self.plugins.parent / 'OBJECT' / 'X.SGO').read_bytes()))
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False):
            drive.run(self.game, 'RM015', 1, 0, None, place=(f'{build}=Plugins/EDF6VehicleCrew.dll', f'{sgo}=OBJECT/X.SGO'),
                      ini=('AirdropTest=2',), calls=0)
        self.assertEqual(seen[0][0], b'our build')
        self.assertEqual(seen[0][1], b'\xef\xbb\xbf; comment\r\n[VehicleCrew]\r\nEnabled=1\r\nCommandHintShown=1\r\nAirdropTest=2\r\nD3DCalls=0\r\n')
        self.assertEqual(seen[0][2], b'sgo')
        self.assertEqual(dll.read_bytes(), b'installed plugin')
        self.assertEqual(ini.read_bytes(), b'\xef\xbb\xbf; comment\r\n[VehicleCrew]\r\nEnabled=1\r\n')
        self.assertFalse((self.plugins.parent / 'OBJECT' / 'X.SGO').exists())
        self.assertEqual(sorted(p.name for p in self.plugins.iterdir()), ['EDF6VehicleCrew.dll', 'EDF6VehicleCrew.ini'])

    def test_placed_file_changed_by_someone_else_is_left(self):
        dll = self.plugins / 'EDF6VehicleCrew.dll'
        dll.write_bytes(b'installed plugin')
        build = self.root / 'build.dll'
        build.write_bytes(b'our build')
        def launch(*_):
            dll.write_bytes(b'another session')
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False):
            drive.run(self.game, 'RM015', 1, 0, None, place=(f'{build}=Plugins/EDF6VehicleCrew.dll',))
        self.assertEqual(dll.read_bytes(), b'another session')
        entry, = drive._manifest(self.game)
        kept = Path(drive.placed_dir(self.game)) / entry['kept']
        self.assertEqual(kept.read_bytes(), b'installed plugin')

    def test_exit_then_same_pid_no_keys_or_quit(self):
        child = Mock(spec=drive.gamelaunch.Game, pid=42)
        child.alive.return_value = False
        def launch(game):
            self.pids.return_value = [42]
            return child
        with patch.object(drive, 'launch', launch), patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive, 'hold_keys') as hold, patch.object(drive, 'command') as send, \
             patch.object(drive.time, 'time', side_effect=[0, 1]), redirect_stdout(io.StringIO()):
            self.pids.return_value = [42]
            self.assertFalse(drive.quit_game(self.game, child))
            self.pids.return_value = []
            self.assertEqual(drive.run(self.game, 'RM015', 1, 20, None, keys=(('enter', 0, 150),)), 1)
            hold.assert_not_called()
            send.assert_called_once_with(self.game, 'mission RM015 1')
            child.alive.assert_called()

    def test_handle_signals_during_observation(self):
        child = Mock(spec=drive.gamelaunch.Game, pid=42)
        child.alive.side_effect = [True, False]
        def launch(game):
            self.pids.return_value = [42]
            return child
        with patch.object(drive, 'launch', launch), patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive, 'hold_keys', side_effect=AssertionError('key sent to replacement')), \
             patch.object(drive, 'command') as send, patch.object(drive.time, 'time', side_effect=[0, 1]), \
             redirect_stdout(io.StringIO()) as out:
            self.assertEqual(drive.run(self.game, 'RM015', 1, 20, None, keys=(('enter', 0, 150),)), 1)
            self.assertIn('exited before the observation', out.getvalue())
            send.assert_called_once_with(self.game, 'mission RM015 1')
        gate = drive.Gate()
        gate.started = child
        child.alive.side_effect = None
        child.alive.return_value = False
        with self.assertRaises(drive.RunEnded):
            drive.command(self.game, 'next M001 1', gate)
        self.assertFalse(self.path('.cmd').exists())

    def test_quit_only_for_sole_launched_pid(self):
        gate = drive.Gate()
        with patch.object(drive, 'command') as send, redirect_stdout(io.StringIO()) as output:
            for pid, active in ((42, [42, 43]), (42, [43]), (42, []), (None, [42])):
                self.pids.return_value = active
                gate.end(gate.QUITTING, lambda: drive.quit_game(self.game, self.child(pid) if pid else None))
                self.assertFalse(gate.quit_sent)
                send.assert_not_called()
            self.assertEqual(len(output.getvalue().splitlines()), 4)
            gate.end(gate.QUITTING, lambda: drive.quit_game(self.game, self.child(42)))
            self.assertTrue(gate.quit_sent)
            send.assert_called_once_with(self.game, 'quit')

    def test_missing_launch_handle_stops_without_quit(self):
        def launch(game):
            self.pids.return_value = [42]
        with patch.object(drive, 'launch', launch), patch.object(drive, 'wait_for', return_value=True), \
             patch.object(drive, 'command') as send, patch.object(drive.gamelaunch, 'abandon') as abandon, \
             patch.object(drive.time, 'sleep'), redirect_stdout(io.StringIO()) as output:
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, quit_wait=1), 1)
        send.assert_called_once_with(self.game, 'mission RM015 1')
        abandon.assert_not_called()
        self.assertIn('no longer running', output.getvalue())

    def test_late_exit_wait_is_owned_and_bounded(self):
        self.pids.return_value = [8]
        for snapshots, result, seconds in (([[8], [8], []], True, 2),
                                             ([[8], [8], [8]], False, 2),
                                             ([[8], [8, 9]], False, 1),
                                             ([[9]], False, 0), ([[]], True, 0)):
            with patch.object(drive, 'game_pids', side_effect=snapshots), \
                    patch.object(drive.time, 'sleep') as nap, patch.object(drive, 'command') as send, \
                    patch.object(drive, 'restore_placed') as restore:
                self.assertEqual(drive._finish_late_exit(self.child(8), 2), result)
                self.assertEqual(nap.call_count, seconds)
                send.assert_not_called()
                restore.assert_not_called()

    def test_a_game_that_outlives_the_run_is_put_back_by_restore(self):
        """The game still running at the run's end (quit_wait passed): nothing is touched then, everything the run put
        there (the placed plugin, the ini, a new SGO, the loadout, the autopilot) is recorded on disk, a new install is
        refused until it is put back, and `drive.py restore` (a later process: nothing kept in memory) puts it back byte
        for byte, mtimes too."""
        dll = self.plugins / 'EDF6VehicleCrew.dll'
        dll.write_bytes(b'installed plugin')
        ini = self.plugins / 'EDF6VehicleCrew.ini'
        ini.write_bytes(b'[VehicleCrew]\r\nEnabled=1\r\n')
        import os
        os.utime(dll, (1_600_000_000, 1_600_000_000))
        build = self.root / 'build.dll'
        build.write_bytes(b'our build')
        sgo = self.root / 'X.SGO'
        sgo.write_bytes(b'sgo')
        loadout = self.root / 'load.ini'
        loadout.write_bytes(b'ours')
        running = []
        self.pids.side_effect = lambda: list(running)

        def launch(*_):
            running.append(123)
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False):
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, place=(f'{build}=Plugins/EDF6VehicleCrew.dll',
                             f'{sgo}=OBJECT/X.SGO'), ini=('Debug=1',), loadout=str(loadout)), 1)
        self.assertEqual(dll.read_bytes(), b'our build')   # the game holds it: not touched
        self.assertTrue(self.path('.dll').exists())
        running.clear()
        with self.assertRaises(RuntimeError) as refused:
            drive.install(self.game)
        self.assertIn('drive.py restore', str(refused.exception))
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game):
            self.assertEqual(drive.main(['restore']), 0)
        self.assertEqual(dll.read_bytes(), b'installed plugin')
        self.assertEqual(int(dll.stat().st_mtime), 1_600_000_000)
        self.assertEqual(ini.read_bytes(), b'[VehicleCrew]\r\nEnabled=1\r\n')
        self.assertFalse((self.plugins.parent / 'OBJECT' / 'X.SGO').exists())
        self.assertEqual(sorted(p.name for p in self.plugins.iterdir()), ['EDF6VehicleCrew.dll', 'EDF6VehicleCrew.ini'])
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game):
            self.assertEqual(drive.main(['restore']), 0)   # nothing left: nothing to do

    def test_a_mission_that_never_starts_closes_the_runs_own_game(self):
        """The game this run launched shows a message box (no mission): that game is closed again (gamelaunch.abandon,
        its pid only) and what was placed is put back in the same run."""
        dll = self.plugins / 'EDF6VehicleCrew.dll'
        dll.write_bytes(b'installed plugin')
        build = self.root / 'build.dll'
        build.write_bytes(b'our build')
        running = []
        self.pids.side_effect = lambda: list(running)

        started = self.child(123, launcher=7)
        def launch(*_):
            running.append(123)
            return started

        def abandon(_game, child, _launcher, *a, **k):
            running.remove(child.pid)
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False), \
             patch.object(drive.gamelaunch, 'abandon', side_effect=abandon) as closed:
            self.assertEqual(drive.run(self.game, 'RM015', 1, 0, None, place=(f'{build}=Plugins/EDF6VehicleCrew.dll',)),
                             1)
        closed.assert_called_once_with(self.game, started, None)
        self.assertEqual(dll.read_bytes(), b'installed plugin')
        self.assertEqual([p.name for p in self.plugins.iterdir()], ['EDF6VehicleCrew.dll'])

    def test_a_run_that_leaves_a_placed_file_fails(self):
        """A run that went well otherwise is non-zero when restore_placed left a file (changed by someone else)."""
        dll = self.plugins / 'EDF6VehicleCrew.dll'
        dll.write_bytes(b'installed plugin')
        build = self.root / 'build.dll'
        build.write_bytes(b'our build')
        done = ['[ 300.0 s] CYCLE done: left and entered again 3 times']
        rc, _, _ = self.cycle_run(done, place=(f'{build}=Plugins/EDF6VehicleCrew.dll',))
        self.assertEqual(rc, 0)   # put back: the run's own outcome
        self.assertEqual(dll.read_bytes(), b'installed plugin')
        rc, _, _ = self.cycle_run(done, place=(f'{build}=Plugins/EDF6VehicleCrew.dll',),
                                  on_launch=lambda: dll.write_bytes(b'another session'))
        self.assertEqual(rc, 1)
        self.assertTrue((self.plugins / (drive.NAME + '.placed') / 'manifest.json').exists())

    def test_unrecorded_files_in_placed_dir_fail_restore(self):
        """An older drive.py's backup (EDF6Autopilot.placed/ without manifest.json, the user's own plugin in it):
        restore says where it is and fails, touching nothing, and install keeps refusing - both see the same thing."""
        placed = self.plugins / (drive.NAME + '.placed')
        placed.mkdir()
        (placed / 'Plugins__EDF6VehicleCrew.dll').write_bytes(b'the user plugin')
        out = io.StringIO()
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game), redirect_stdout(out):
            self.assertEqual(drive.main(['restore']), 1)
        self.assertIn('Plugins__EDF6VehicleCrew.dll', out.getvalue())
        self.assertIn('Mods/Plugins/EDF6VehicleCrew.dll', out.getvalue())
        self.assertEqual((placed / 'Plugins__EDF6VehicleCrew.dll').read_bytes(), b'the user plugin')
        with self.assertRaises(RuntimeError):
            drive.install(self.game)
        (placed / 'Plugins__EDF6VehicleCrew.dll').unlink()   # dealt with by hand
        with patch.object(drive.gamedir, 'find_or_dev', return_value=self.game):
            self.assertEqual(drive.main(['restore']), 0)
        self.assertFalse(placed.exists())

    def test_placement_that_failed_before_its_payload_leaves_nothing(self):
        """The manifest write or the copy of the original failing: no copy without an entry, no entry without a
        placement - placed_dir gone, the original untouched, a restore with nothing to do."""
        dll = self.plugins / 'EDF6VehicleCrew.dll'
        dll.write_bytes(b'installed plugin')
        placed = self.plugins / (drive.NAME + '.placed')
        with patch.object(drive, '_write_manifest', side_effect=OSError('disk full')):
            with self.assertRaises(OSError):
                drive.place_file(self.game, 'Plugins/EDF6VehicleCrew.dll', b'our build')
        self.assertFalse(placed.exists())
        self.assertEqual(dll.read_bytes(), b'installed plugin')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertFalse(placed.exists())
        with patch.object(os, 'fsync', side_effect=OSError('locked')):
            with self.assertRaises(OSError):
                drive.place_file(self.game, 'Plugins/EDF6VehicleCrew.dll', b'our build')
        self.assertFalse(placed.exists())
        self.assertEqual(dll.read_bytes(), b'installed plugin')
        with patch.object(os, 'fsync', side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                drive.place_file(self.game, 'Plugins/EDF6VehicleCrew.dll', b'our build')
        self.assertFalse(placed.exists())
        self.assertEqual(dll.read_bytes(), b'installed plugin')

    def test_partial_backup_never_publishes_manifest_or_payload(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        with self.partial_binary_write(backup=True), patch.object(drive, '_write_manifest') as publish, \
                self.assertRaisesRegex(OSError, 'disk full'):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        publish.assert_not_called()
        self.assertEqual(target.read_bytes(), b'installed')
        self.assertFalse(drive.anything_left(self.game))

    def test_backup_digest_checked_before_manifest(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        with patch.object(os, 'fsync', lambda fd: os.ftruncate(fd, 2)), \
                patch.object(drive, '_write_manifest') as publish, self.assertRaisesRegex(OSError, 'backup'):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        publish.assert_not_called()
        self.assertEqual(target.read_bytes(), b'installed')
        self.assertFalse(drive.anything_left(self.game))

    def test_interrupted_backup_before_manifest_can_be_cleaned(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        crash = self.root / 'crash'

        def snapshot(fd):
            os.ftruncate(fd, 2)
            drive.shutil.copytree(self.game, crash)
            raise KeyboardInterrupt

        with patch.object(os, 'fsync', snapshot), self.assertRaises(KeyboardInterrupt):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        backup, = (Path(drive.placed_dir(str(crash))) / 'originals').iterdir()
        self.assertEqual(backup.suffix, '.part')
        self.assertEqual(backup.read_bytes(), b'in')
        self.assertTrue(drive.restore_placed(str(crash)))
        self.assertFalse(drive.anything_left(str(crash)))
        self.assertEqual((crash / target.relative_to(self.game)).read_bytes(), b'installed')

    def test_lost_manifest_preserves_original(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        folder = Path(drive.placed_dir(self.game))
        backup, = (folder / 'originals').iterdir()
        self.assertEqual(backup.suffix, '.bak')
        for contents in ('', '[]'):
            (folder / 'manifest.json').write_text(contents)
            with redirect_stdout(io.StringIO()) as output:
                self.assertFalse(drive.restore_placed(self.game))
            self.assertIn(str(backup), output.getvalue())
            self.assertEqual(backup.read_bytes(), b'installed')
            self.assertEqual(target.read_bytes(), b'ours')
        self.assertFalse(drive.restore_placed(self.game))

    def test_restored_requires_boolean_true(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        entry, = drive._manifest(self.game)
        drive._write_manifest(self.game, [dict(entry, restored='false')])
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(target.read_bytes(), b'installed')

    def test_recheck_before_backup_deletion(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        entry, = drive._manifest(self.game)
        backup = Path(drive.placed_dir(self.game)) / entry['kept']
        write = drive._write_manifest

        def edit_after_commit(game, entries):
            write(game, entries)
            if entries and entries[0].get('restored') is True:
                target.write_bytes(b'external')

        with patch.object(drive, '_write_manifest', edit_after_commit):
            self.assertFalse(drive.restore_placed(self.game))
        self.assertFalse(drive.restore_placed(self.game))
        self.assertEqual(target.read_bytes(), b'external')
        self.assertEqual(backup.read_bytes(), b'installed')
        self.assertEqual(drive._manifest(self.game), [dict(entry, restored=True)])

    @contextmanager
    def edit_after_close(self, target):
        open_file = drive.modfiles.open_making_dirs

        @contextmanager
        def edit(path, mode):
            with open_file(path, mode) as stream:
                yield stream
            if Path(path) == target.with_name(target.name + '.tmp-edf6'):
                target.write_bytes(b'external')

        with patch.object(drive.modfiles, 'open_making_dirs', edit):
            yield

    def test_atomic_write_expect_after_close(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'ours')
        digest = drive._sha(target)
        with self.edit_after_close(target), self.assertRaises(drive.modfiles.ChangedMeanwhile):
            drive.modfiles.atomic_write(str(target), b'new', expect=digest)
        self.assertEqual(list(self.plugins.iterdir()), [target])
        self.assertEqual(target.read_bytes(), b'external')
        target.unlink()
        with self.assertRaises(drive.modfiles.ChangedMeanwhile):
            drive.modfiles.atomic_write(str(target), b'new', expect=digest)
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_replace_conflict_rolls_back_manifest(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        folder = Path(drive.placed_dir(self.game))
        manifest = folder / 'manifest.json'
        before = manifest.read_bytes()
        with self.edit_after_close(target), self.assertRaises(drive.modfiles.ChangedMeanwhile):
            drive.replace_placed(self.game, 'Plugins/crew.dll', b'next')
        self.assertEqual(target.read_bytes(), b'external')
        self.assertEqual(manifest.read_bytes(), before)
        self.assertEqual((folder / json.loads(before)[0]['kept']).read_bytes(), b'installed')

    def test_restore_conflict_preserves_both(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        entry, = drive._manifest(self.game)
        with self.edit_after_close(target):
            self.assertFalse(drive.restore_placed(self.game))
        self.assertEqual(target.read_bytes(), b'external')
        self.assertEqual(drive._manifest(self.game), [entry])
        self.assertEqual((Path(drive.placed_dir(self.game)) / entry['kept']).read_bytes(), b'installed')

    def test_placement_cannot_target_recovery_folder(self):
        with self.assertRaises(ValueError):
            drive.place_file(self.game, f'Plugins/{drive.NAME}.placed/manifest.json', b'ours')
        self.assertFalse(drive.anything_left(self.game))

    def test_backup_created_exclusively(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        foreign = []

        def collide(path, mode='r', *args, **kwargs):
            if mode == 'xb' and Path(path).parent.name == 'originals':
                foreign.append(Path(path))
                foreign[0].write_bytes(b'theirs')
            return open(path, mode, *args, **kwargs)

        with patch.object(drive, 'open', collide, create=True), self.assertRaises(FileExistsError):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        self.assertEqual(foreign[0].read_bytes(), b'theirs')
        self.assertEqual(target.read_bytes(), b'installed')
        self.assertEqual(drive._manifest(self.game), [])

    def test_distinct_durable_backup_for_manifest_named_target(self):
        target = self.plugins.parent / 'manifest.json'
        target.write_bytes(b'installed')
        os.utime(target, ns=(1234567890000000000, 1234567890123456700))
        stamp = target.stat().st_mtime_ns
        folder = Path(drive.placed_dir(self.game))
        events = []
        sync, replace = os.fsync, os.replace

        def flushed(fd):
            sync(fd)
            events.append('sync')

        def publish(src, dst):
            if Path(dst) == folder / 'manifest.json':
                self.assertEqual(events, ['sync', 'sync'])
                backup, = (folder / 'originals').iterdir()
                self.assertEqual(backup.read_bytes(), b'installed')
                events.append('manifest')
            if Path(dst) == target:
                self.assertEqual(events, ['sync', 'sync', 'manifest', 'sync'])
            replace(src, dst)

        with patch.object(os, 'fsync', flushed), patch.object(os, 'replace', publish):
            drive.place_file(self.game, 'manifest.json', b'ours')
        entry, = drive._manifest(self.game)
        self.assertEqual(entry['dest'], 'manifest.json')
        self.assertEqual(entry['mtime_ns'], stamp)
        backup = folder / entry['kept']
        self.assertEqual(backup.parent, folder / 'originals')
        self.assertNotIn('manifest', backup.name)
        self.assertEqual(target.read_bytes(), b'ours')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(target.read_bytes(), b'installed')
        self.assertEqual(target.stat().st_mtime_ns, stamp)

    def test_restore_old_manifest_uses_kept(self):
        folder = Path(drive.placed_dir(self.game))
        folder.mkdir()
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'ours')
        backup = folder / 'Plugins__crew.dll'
        backup.write_bytes(b'installed')
        stamp = backup.stat().st_mtime_ns
        drive._write_manifest(self.game, [dict(dest='Plugins/crew.dll', kept=backup.name,
                                               original_sha256=drive._sha(backup), payload_sha256=drive._sha(target))])
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(target.read_bytes(), b'installed')
        self.assertEqual(target.stat().st_mtime_ns, stamp)
        self.assertFalse(folder.exists())

    def test_old_identical_original_uses_verified_backup_time(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'installed')
        entry, = drive._manifest(self.game)
        del entry['mtime_ns']
        drive._write_manifest(self.game, [entry])
        backup = Path(drive.placed_dir(self.game)) / entry['kept']
        stamp = 1234567890123456700
        os.utime(backup, ns=(stamp, stamp))
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(target.stat().st_mtime_ns, stamp)

    def test_old_identical_original_ignores_changed_backup_time(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'installed')
        entry, = drive._manifest(self.game)
        del entry['mtime_ns']
        drive._write_manifest(self.game, [entry])
        backup = Path(drive.placed_dir(self.game)) / entry['kept']
        backup.write_bytes(b'changed')
        stamp = 1234567890123456700
        os.utime(target, ns=(stamp, stamp))
        self.assertFalse(drive.restore_placed(self.game))
        self.assertEqual(target.stat().st_mtime_ns, stamp)
        self.assertEqual(backup.read_bytes(), b'changed')
        self.assertEqual(drive._manifest(self.game)[0]['kept'], entry['kept'])

    def test_wrong_original_digest_never_discards_only_backup(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        entry, = drive._manifest(self.game)
        entry['original_sha256'] = entry['payload_sha256']
        backup = Path(drive.placed_dir(self.game), entry['kept'])
        for restored in (False, True):
            entry['restored'] = restored
            drive._write_manifest(self.game, [entry])
            self.assertFalse(drive.restore_placed(self.game))
            self.assertEqual(backup.read_bytes(), b'installed')
            self.assertEqual(target.read_bytes(), b'ours')
            self.assertEqual(drive._manifest(self.game)[0]['kept'], entry['kept'])

    def test_restore_partial_write_then_rerun(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        stamp = target.stat().st_mtime_ns
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        with self.partial_binary_write(), self.assertRaisesRegex(OSError, 'disk full'):
            drive.restore_placed(self.game)
        self.assertEqual(target.read_bytes(), b'ours')
        entry, = drive._manifest(self.game)
        self.assertEqual((Path(drive.placed_dir(self.game)) / entry['kept']).read_bytes(), b'installed')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(target.read_bytes(), b'installed')
        self.assertEqual(target.stat().st_mtime_ns, stamp)

    def test_restore_identical_payload_resets_original_mtime(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        stamp = 1234567890123456700
        os.utime(target, ns=(stamp, stamp))
        drive.place_file(self.game, 'Plugins/crew.dll', b'installed')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(target.stat().st_mtime_ns, stamp)

    def test_restore_commits_before_removing_backup(self):
        target = self.plugins / 'crew.dll'
        for step in ('manifest', 'delete', 'after_delete'):
            with self.subTest(step=step):
                target.write_bytes(b'installed')
                drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
                entry, = drive._manifest(self.game)
                backup = Path(drive.placed_dir(self.game)) / entry['kept']
                remove = os.remove

                def interrupt(path):
                    if Path(path) == backup:
                        if step == 'after_delete':
                            remove(path)
                        raise KeyboardInterrupt
                    remove(path)

                fault = (patch.object(drive, '_write_manifest', side_effect=KeyboardInterrupt)
                         if step == 'manifest' else patch.object(os, 'remove', interrupt))
                with fault, self.assertRaises(KeyboardInterrupt):
                    drive.restore_placed(self.game)
                self.assertEqual(target.read_bytes(), b'installed')
                if step == 'after_delete':
                    self.assertFalse(backup.exists())
                    target.write_bytes(b'later edit')
                else:
                    self.assertEqual(backup.read_bytes(), b'installed')
                self.assertTrue(drive.restore_placed(self.game))
                self.assertEqual(target.read_bytes(), b'later edit' if step == 'after_delete' else b'installed')
                self.assertFalse(drive.anything_left(self.game))

    def test_restore_checks_published_digest(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        replace = os.replace

        def corrupt(src, dst):
            replace(src, dst)
            if Path(dst) == target:
                target.write_bytes(b'changed')

        with patch.object(os, 'replace', corrupt), self.assertRaisesRegex(OSError, 'digest'):
            drive.restore_placed(self.game)
        entry, = drive._manifest(self.game)
        self.assertEqual((Path(drive.placed_dir(self.game)) / entry['kept']).read_bytes(), b'installed')
        self.assertEqual(target.read_bytes(), b'changed')

    def test_placement_preserves_change_after_backup(self):
        target = self.plugins / 'crew.dll'
        target.write_bytes(b'installed')
        sync = os.fsync

        def edit(fd):
            sync(fd)
            if list(self.plugins.glob('*.tmp')):
                target.write_bytes(b'theirs')

        with patch.object(os, 'fsync', edit), self.assertRaisesRegex(RuntimeError, 'changed'):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        self.assertEqual(target.read_bytes(), b'theirs')
        self.assertFalse(list(self.plugins.glob('*.tmp')))

    def test_partial_placement_rolls_back_before_restore(self):
        dll = self.plugins / 'crew.dll'
        dll.write_bytes(b'installed\x00plugin\xff')
        with self.partial_binary_write(), self.assertRaisesRegex(OSError, 'disk full'):
            drive.place_file(self.game, 'Plugins/crew.dll', b'our build')
        self.assertEqual(dll.read_bytes(), b'installed\x00plugin\xff')
        self.assertEqual(drive._manifest(self.game), [])
        self.assertEqual(list(self.plugins.iterdir()), [dll])

    def test_restore_removes_only_interrupted_placement_temp(self):
        # Snapshot the disk before publication, without any of place_file's exception cleanup.
        crash = self.root / 'crash'
        folder = self.plugins / 'clips'
        folder.mkdir()
        other = folder / 'clip.wav.tmp'
        other.write_bytes(b'not ours')
        sync = os.fsync

        def snapshot(fd):
            sync(fd)
            if not list(folder.glob('EDF6Autopilot.*.tmp')):
                return  # manifest fsync
            staged, = set(folder.iterdir()) - {other}
            self.assertEqual(staged.read_bytes(), b'our clip')
            self.assertFalse((folder / 'clip.wav').exists())
            drive.shutil.copytree(self.game, crash)
            (crash / staged.relative_to(self.game)).write_bytes(b'ou')

        with patch.object(os, 'fsync', snapshot):
            drive.place_file(self.game, 'Plugins/clips/clip.wav', b'our clip')
        self.assertTrue(crash.exists())
        self.assertTrue(drive.restore_placed(str(crash)))
        saved = crash / other.relative_to(self.game)
        self.assertEqual(list(saved.parent.iterdir()), [saved])
        self.assertEqual(saved.read_bytes(), b'not ours')
        self.assertFalse(drive.anything_left(str(crash)))

    def test_placement_checks_staged_digest(self):
        dll = self.plugins / 'crew.dll'
        dll.write_bytes(b'installed')
        def truncate_stage(fd):
            if list(self.plugins.glob('*.tmp')):
                os.ftruncate(fd, 2)

        with patch.object(os, 'fsync', truncate_stage), self.assertRaisesRegex(OSError, 'staged payload'):
            drive.place_file(self.game, 'Plugins/crew.dll', b'our build')
        self.assertEqual(dll.read_bytes(), b'installed')
        self.assertEqual(list(self.plugins.iterdir()), [dll])

    def test_placement_does_not_replace_a_late_arrival(self):
        for new in (True, False):
            target = self.plugins / f'new-{new}.ini'
            with self.subTest(new=new), patch.object(os, 'fsync', lambda fd: target.write_bytes(b'theirs')):
                with self.assertRaises(FileExistsError):
                    drive.place_file(self.game, f'Plugins/{target.name}', b'ours', new=new)
                self.assertEqual(target.read_bytes(), b'theirs')
                self.assertEqual(list(self.plugins.iterdir()), [target])
                target.unlink()

    def test_placement_does_not_remove_an_unowned_temp(self):
        dll = self.plugins / 'crew.dll'
        dll.write_bytes(b'installed')
        foreign = []

        def race(path, mode='r', *args, **kwargs):
            if mode == 'xb' and Path(path).parent == self.plugins:
                foreign.append(Path(path))
                foreign[0].write_bytes(b'theirs')
            return open(path, mode, *args, **kwargs)

        with patch.object(drive, 'open', race, create=True), self.assertRaises(FileExistsError):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertTrue(foreign[0].exists())
        self.assertEqual(foreign[0].read_bytes(), b'theirs')
        self.assertEqual(dll.read_bytes(), b'installed')

    def test_interrupt_after_publication_preserves_backup(self):
        dll = self.plugins / 'crew.dll'
        dll.write_bytes(b'installed')
        replace = os.replace

        def interrupt(src, dst):
            replace(src, dst)
            if Path(dst) == dll:
                raise KeyboardInterrupt

        with patch.object(os, 'replace', interrupt), self.assertRaises(KeyboardInterrupt):
            drive.place_file(self.game, 'Plugins/crew.dll', b'ours')
        self.assertEqual(dll.read_bytes(), b'ours')
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(dll.read_bytes(), b'installed')
        self.assertEqual(list(self.plugins.iterdir()), [dll])

    def test_restore_removes_the_folders_a_placement_made(self):
        """A placement into folders that were not there (wtfxrun's clips in Plugins/EDF6VehicleCrew_wt) takes them back
        with its files; a folder someone else put a file in since stays, with that file."""
        for n in ('a.wav', 'b.wav'):
            drive.place_file(self.game, f'Plugins/EDF6VehicleCrew_wt/{n}', b'clip')
        drive.place_file(self.game, 'Plugins/deep/er/c.wav', b'clip')
        with redirect_stdout(io.StringIO()):
            self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(list(self.plugins.iterdir()), [])
        drive.place_file(self.game, 'Plugins/EDF6VehicleCrew_wt/a.wav', b'clip')
        theirs = self.plugins / 'EDF6VehicleCrew_wt' / 'theirs.wav'
        theirs.write_bytes(b'not ours')
        with redirect_stdout(io.StringIO()):
            self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(sorted(p.name for p in self.plugins.rglob('*')), ['EDF6VehicleCrew_wt', 'theirs.wav'])

    def test_restore_refuses_while_the_game_runs(self):
        build = self.root / 'build.dll'
        build.write_bytes(b'our build')
        drive.install(self.game)
        drive.place_file(self.game, 'Plugins/EDF6VehicleCrew.dll', b'our build')
        self.pids.return_value = [123]
        with self.assertRaises(RuntimeError):
            drive.restore_placed(self.game)
        self.assertEqual((self.plugins / 'EDF6VehicleCrew.dll').read_bytes(), b'our build')
        self.pids.return_value = []
        self.assertTrue(drive.restore_placed(self.game))
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_loadout_changed_during_the_run_is_left(self):
        source = self.root / 'load.ini'
        source.write_bytes(b'ours')
        def launch(*_):
            (self.plugins / drive.LOADOUT).write_bytes(b'changed')
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False):
            drive.run(self.game, 'RM015', 1, 0, None, loadout=str(source))
        self.assertEqual((self.plugins / drive.LOADOUT).read_bytes(), b'changed')

    def test_modified_dll_not_deleted(self):
        drive.install(self.game)
        self.path('.dll').write_bytes(b'new user version')
        with self.assertRaises(RuntimeError):
            drive.uninstall(self.game)
        self.assertEqual(self.path('.dll').read_bytes(), b'new user version')

    def test_running_game_blocks_install_even_under_python_optimized(self):
        self.pids.return_value = [123]
        with self.assertRaises(RuntimeError):
            drive.install(self.game)
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_failed_initial_command_cleans_install(self):
        with patch.object(drive, 'command', side_effect=OSError('write failed')):
            with self.assertRaises(OSError):
                drive.run(self.game, 'RM015', 1, 0, None)
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_failed_log_copy_still_cleans_install(self):
        def launch(*_):
            self.path('.log').write_text('generated')
        with patch.object(drive, 'launch', side_effect=launch), patch.object(drive, 'wait_for', return_value=False):
            with self.assertRaises(OSError):
                drive.run(self.game, 'RM015', 1, 0, str(self.root / 'missing' / 'log'))
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_run_token_and_inputs(self):
        with patch.object(drive.os, 'urandom', return_value=bytes(range(16))) as random:
            drive.install(self.game)
        random.assert_called_once_with(16)
        token = bytes(range(16)).hex()
        self.assertEqual(self.path('.run').read_bytes(), token.encode())
        self.assertEqual(json.loads(self.path('.session.json').read_bytes())['run'], token)
        drive.command(self.game, 'mission RM015 1\nmem\r\nrunning')
        self.assertEqual(self.path('.cmd').read_text().splitlines(),
                         [token + ' ' + line for line in ('mission RM015 1', 'mem', 'running')])
        self.pids.return_value = [123]
        states = []
        with patch.object(drive.time, 'sleep', side_effect=lambda _: states.append(self.path('.keys').read_text())):
            drive.key(self.game, 'enter', 100)
        self.assertEqual(states, [token + ' 0d', token])
        self.pids.return_value = []
        drive.uninstall(self.game)
        self.assertFalse(self.path('.run').exists())
        drive.install(self.game)
        self.assertNotEqual(self.path('.run').read_text(), token)

    def test_failed_run_write(self):
        with patch.object(drive.modfiles, 'atomic_write', side_effect=OSError('disk full')) as write:
            with self.assertRaises(OSError):
                drive.install(self.game)
        self.assertEqual(Path(write.call_args.args[0]), self.path('.run'))
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_untagged_plugin_refused(self):
        old = self.root / 'old.dll'
        old.write_bytes(drive.MUTED.encode())
        with self.assertRaisesRegex(RuntimeError, 'run token'):
            drive.install(self.game, str(old))
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_keys_need_a_running_session(self):
        with self.assertRaises(RuntimeError):
            drive.key(self.game, 'enter', 150)
        self.assertFalse(self.path('.keys').exists())

    def test_interrupted_key_hold_releases_keys(self):
        drive.install(self.game)
        self.pids.return_value = [123]
        with patch.object(drive.time, 'sleep', side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):
                drive.key(self.game, 'enter', 150)
        self.assertEqual(self.path('.keys').read_text(), self.path('.run').read_text())

    def test_handle_apis_are_pointer_sized(self):
        for lib, name in ((drive.user32, 'GetForegroundWindow'), (drive.user32, 'GetDC'),
                          (drive.gdi32, 'CreateCompatibleDC'), (drive.gdi32, 'SelectObject')):
            self.assertEqual(ctypes.sizeof(getattr(lib, name).restype), ctypes.sizeof(ctypes.c_void_p))
        self.assertEqual(drive.user32.GetClientRect.argtypes[0], ctypes.wintypes.HWND)

    def test_capture_restores_bitmap_before_read_and_releases_on_failure(self):
        calls = []
        def rect(hwnd, dest):
            dest._obj.right, dest._obj.bottom = 8, 8
            return 1
        u, g = Mock(), Mock()
        u.GetClientRect.side_effect = rect
        u.GetDC.return_value = 0x123456789
        u.PrintWindow.return_value = 1
        g.CreateCompatibleDC.return_value = 0x234567890
        g.CreateCompatibleBitmap.return_value = 0x345678901
        g.SelectObject.side_effect = lambda dc, obj: calls.append(('select', obj)) or 0x456789012
        g.GetDIBits.side_effect = lambda *args: calls.append(('read', args[1])) or 0
        with patch.object(drive, 'user32', u), patch.object(drive, 'gdi32', g), \
             patch.dict(sys.modules, {'PIL': Mock()}):
            with self.assertRaisesRegex(RuntimeError, 'complete image'):
                drive.capture(0x567890123)
        self.assertEqual(calls, [('select', 0x345678901), ('select', 0x456789012), ('read', 0x345678901)])
        g.DeleteObject.assert_called_once_with(0x345678901)
        g.DeleteDC.assert_called_once_with(0x234567890)
        u.ReleaseDC.assert_called_once_with(0x567890123, 0x123456789)

    def test_launch_goes_through_gamelaunch_never_steam(self):
        # pylib/gamelaunch.py starts LaunchGame.exe itself: no steam:// URL is opened, no Steam window clicked.
        u = Mock()
        u.GetForegroundWindow.return_value = 77
        seen = []

        drive.install(self.game)
        def fake(game, on_window=None, env_extra=None):
            self.assertEqual(env_extra, {'EDF6_AUTOPILOT_RUN': self.path('.run').read_text()})
            seen.append(game)
            on_window(123)
            return self.child(9, 123, 8)
        with patch.object(drive, 'user32', u), patch.object(drive, 'set_priority'), \
                patch.object(drive.gamelaunch, 'launch', side_effect=fake), patch.object(drive, 'hide') as hide, patch.object(drive, 'where', return_value='off screen'),              patch.object(drive.os, 'startfile', create=True) as start, redirect_stdout(io.StringIO()):
            self.assertEqual(drive.launch(self.game).pid, 9)
        self.assertEqual(seen, [self.game])
        hide.assert_called_once_with(123)
        u.SetForegroundWindow.assert_called_once_with(77)
        start.assert_not_called()
        u.PostMessageW.assert_not_called()

    def test_launch_failure_ends_the_run_at_once_and_puts_back(self):
        out = io.StringIO()
        with patch.object(drive, 'launch', side_effect=drive.gamelaunch.LaunchFailed('Steam is not running')),              patch.object(drive, 'wait_for') as wait, redirect_stdout(out):
            rc = drive.run(self.game, 'RM015', 1, 45, None)
        self.assertEqual(rc, 1)
        wait.assert_not_called()
        self.assertIn('the game did not start: Steam is not running', out.getvalue())
        self.assertFalse(drive.anything_left(self.game))

    def test_wait_for_stops_at_a_message_box(self):
        out = io.StringIO()
        with patch.object(drive, 'rows', return_value=[]), patch.object(drive, 'game_pids', return_value=[5]),              patch.object(drive.gamelaunch, 'windows', return_value=[(1, 5, '#32770', 'Error')]),              patch.object(drive.gamelaunch, 'dialog_text', return_value='Error / data files missing'),              patch.object(drive.time, 'sleep') as nap, redirect_stdout(out):
            self.assertFalse(drive.wait_for(self.game, 'PlayMission_Offline', 240, Mock(pid=5)))
        nap.assert_not_called()
        self.assertIn('data files missing', out.getvalue())

    def test_failed_mode_switch_ends_a_cycle_before_its_first_mission(self):
        refused = "[2.0 s] SCRIPT HQMain: the pack's mode not entered, the menu as is"
        armed = '[1.0 s] CYCLE armed: leave and enter again 12 times, back in by PlayMission_Offline'
        with patch.object(drive, 'launch'), patch.object(drive, 'rows', return_value=[armed, refused]), \
             patch.object(drive.time, 'sleep') as nap, redirect_stdout(io.StringIO()) as output:
            rc = drive.run(self.game, 'range', 1, 45, None, cycle=(12, 20, False))
        nap.assert_not_called()
        self.assertEqual(rc, 1)
        self.assertIn(refused, output.getvalue())
        self.assertFalse(drive.anything_left(self.game))

    def test_help_prints_the_usage_and_touches_nothing(self):
        for argv in (['run', '--help'], ['run', 'RM015', '-h'], ['--help'], ['help'], ['launch', '--help']):
            out = io.StringIO()
            with patch.object(drive, 'command_main') as body, patch.object(drive.gamelease, 'lease') as lease,                  redirect_stdout(out):
                self.assertEqual(drive.main(argv), 0, argv)
            body.assert_not_called()
            lease.assert_not_called()
            self.assertIn('drive.py run [MISSION]', out.getvalue())

    def test_nudge_tells_a_pulled_cursor_from_a_free_one(self):
        def fake_user32(pull):
            u = Mock()
            at = {'x': 100, 'y': 200}

            def get(p):
                p._obj.x, p._obj.y = (1919, 540) if pull and (at['x'], at['y']) == (140, 240) else (at['x'], at['y'])
                return 1

            def put(x, y):
                at['x'], at['y'] = x, y
                return 1
            u.GetCursorPos.side_effect = get
            u.SetCursorPos.side_effect = put
            u.GetSystemMetrics.side_effect = lambda i: {76: 0, 77: 0, 78: 1920, 79: 1080}[i]
            return u, at
        for pull, word in ((False, 'stayed there'), (True, 'PULLED to the edge in 100/100')):
            with self.subTest(pull=pull):
                u, at = fake_user32(pull)
                with patch.object(drive, 'user32', u), patch.object(drive.time, 'sleep'):
                    verdict = REAL_WATCH.__new__(REAL_WATCH)
                    verdict.nudges = []
                    self.assertIn(word, verdict.nudge())
                self.assertEqual((at['x'], at['y']), (100, 200))   # put back where it was

    def test_process_query_failure_is_not_game_closed(self):
        self.pid_patch.stop()
        with patch.object(drive.gamelaunch, 'processes', side_effect=OSError(5, 'CreateToolhelp32Snapshot')):
            with self.assertRaises(OSError):
                drive.install(self.game)
        self.assertEqual(list(self.plugins.iterdir()), [])



class DuringRaceTest(DriverTest):
    """`during` (tools/perfrun.py's legs, a daemon thread) against drive.run's end, the interleavings forced with
    Events (no timing): nothing it writes may land after the run's quit (overwriting it) or after the restore
    (left in the game folder, every later install refused: SESSION_EXTS)."""

    def session(self, during, *, seconds, pids, on_command=None, on_restore=None):
        """drive.run with `during` on its own thread and a gate; the launch, the log waits and the desktop faked."""
        real_command = drive.command
        real_restore = drive.restore_placed

        def command(game, text, gate=None):
            real_command(game, text, gate)
            if on_command:
                on_command(text)

        def restore(game):
            if on_restore:
                on_restore('before')
            ok = real_restore(game)
            if on_restore:
                on_restore('after')
            return ok
        launched: list = []
        self.pids.side_effect = lambda: pids() if launched else []   # closed for the install, running once launched
        gate = drive.Gate()
        def launch(game):
            launched.append(1)
            return self.child(42, 1, 2)
        with patch.object(drive, 'launch', side_effect=launch), \
             patch.object(drive, 'wait_for', return_value=True), patch.object(drive, 'rows', return_value=[SILENT]), \
             patch.object(drive, 'command', side_effect=command), \
             patch.object(drive, 'restore_placed', side_effect=restore), redirect_stdout(io.StringIO()):
            rc = drive.run(self.game, 'range', 1, seconds, None, every=0.02, quit_wait=5,
                           during=lambda: during(gate), gate=gate)
        return rc

    def test_game_gone_then_restored_nothing_written_after(self):
        """Path A: the game is gone, drive.run puts everything back (uninstall); a key held across it is not released
        into the folder afterwards, and a `next` after it is refused, not written."""
        import threading
        pressed, restored, done = threading.Event(), threading.Event(), threading.Event()
        said: list = []
        real_sleep = drive.time.sleep
        worker: list = []

        def sleep(sec):
            if threading.current_thread() in worker:   # the key's hold: until everything is put back
                pressed.set()
                restored.wait(10)
                return
            real_sleep(min(sec, 0.01))

        def during(gate):
            worker.append(threading.current_thread())
            try:
                drive.key(self.game, 'enter', 5000, gate)
                said.append('key released')
                try:
                    drive.command(self.game, 'next M001 1', gate)
                    said.append('next written')
                except drive.RunEnded:
                    said.append('next refused')
            finally:
                done.set()

        with patch.object(drive.time, 'sleep', side_effect=sleep):
            rc = self.session(during, seconds=100, pids=lambda: [] if pressed.is_set() else [42],
                              on_restore=lambda when: when == 'after' and restored.set())
        self.assertTrue(done.wait(10))
        self.assertEqual(rc, 1)
        self.assertEqual(said, ['key released', 'next refused'])
        self.assertEqual(list(self.plugins.iterdir()), [], 'nothing left in the game folder after the restore')
        drive.install(self.game)   # a later run is not refused by a leftover .keys / .cmd

    def test_deadline_quit_is_not_overwritten(self):
        """Path B: the deadline: drive.run writes quit; a `next` handed after it is refused, so the plugin still reads
        quit (the game leaves, everything is put back)."""
        import threading
        quitted, attempted = threading.Event(), threading.Event()
        said: list = []
        seen: list = []

        def during(gate):
            quitted.wait(10)
            try:
                drive.command(self.game, 'next M001 1', gate)
                said.append('next written')
            except drive.RunEnded:
                said.append('next refused')
            attempted.set()

        def on_command(text):
            if text == 'quit':
                quitted.set()
                attempted.wait(10)   # the `next` tried while the game still runs, before anything is put back
                wire = self.path('.cmd').read_text()
                self.assertTrue(wire.startswith(self.path('.run').read_text() + ' '))
                seen.append(wire.split(' ', 1)[1])

        rc = self.session(during, seconds=0, pids=lambda: [] if seen else [42], on_command=on_command)
        self.assertEqual(said, ['next refused'])
        self.assertEqual(seen, ['quit'], 'the plugin still reads quit')
        self.assertEqual(rc, 0)
        self.assertEqual(list(self.plugins.iterdir()), [])

    def test_late_low_memory_callback_cannot_write_after_close(self):
        gate = drive.Gate()
        busy = Mock()
        with use_test_drive():
            import perfrun
            perfrun.watch_busy(busy, self.game, gate)
        low_memory = busy.start.call_args.args[1]
        gate.end(drive.Gate.CLOSED)
        low_memory()
        self.assertFalse(self.path('.cmd').exists())
        self.assertEqual(gate.state, drive.Gate.CLOSED)

    def test_failed_quit_can_be_sent_once_on_next_end(self):
        gate = drive.Gate()
        send = Mock(side_effect=[OSError('locked'), None])
        with self.assertRaisesRegex(OSError, 'locked'):
            gate.end(drive.Gate.QUITTING, send)
        self.assertEqual(gate.state, drive.Gate.QUITTING)
        with self.assertRaises(drive.RunEnded), gate.writing():
            self.fail('ordinary writes must stay blocked')
        gate.end(drive.Gate.QUITTING, send)
        gate.end(drive.Gate.QUITTING, send)
        self.assertEqual(send.call_count, 2)

    def test_failed_quit_cannot_retry_after_close(self):
        gate = drive.Gate()
        send = Mock(side_effect=OSError('locked'))
        with self.assertRaises(OSError):
            gate.end(drive.Gate.QUITTING, send)
        gate.end(drive.Gate.CLOSED, send)
        gate.end(drive.Gate.QUITTING, send)
        send.assert_called_once_with()
        self.assertEqual(gate.state, drive.Gate.CLOSED)

    def test_quit_written_only_on_first_transition(self):
        gate = drive.Gate()
        drive.install(self.game)
        self.pids.return_value = [42]
        quit_game = Mock(side_effect=lambda: drive.quit_game(self.game, self.child(42)))
        gate.end(drive.Gate.QUITTING, quit_game)
        quit_game.assert_called_once_with()
        self.assertEqual(self.path('.cmd').read_bytes(), self.path('.run').read_bytes() + b' quit')
        self.path('.cmd').unlink()  # consumed by the plugin
        gate.end(drive.Gate.QUITTING, quit_game)
        gate.end(drive.Gate.CLOSED, quit_game)
        quit_game.assert_called_once_with()
        self.assertFalse(self.path('.cmd').exists())

    def test_write_under_way_finishes_before_the_end(self):
        """A write that took the gate first finishes before the quit is written (the quit is the last word)."""
        import threading
        inside, quitted = threading.Event(), threading.Event()
        gate = drive.Gate()
        order: list = []

        def writer():
            with gate.writing():
                inside.set()
                quitted.wait(0.3)   # the end waits on the lock: it cannot come in between
                order.append('next')
        t = threading.Thread(target=writer)
        t.start()
        inside.wait(10)
        gate.end(drive.Gate.QUITTING, lambda: (order.append('quit'), quitted.set()))
        t.join(10)
        self.assertEqual(order, ['next', 'quit'])
        with self.assertRaises(drive.RunEnded):
            with gate.writing():
                pass
        with gate.writing(release=True):   # a key's release still allowed until CLOSED
            pass
        gate.end(drive.Gate.CLOSED)
        with self.assertRaises(drive.RunEnded):
            with gate.writing(release=True):
                pass

    def test_key_option_refuses_nan_inf_and_negatives(self):
        for bad in ('4d@nan', '4d@inf', '4d@-1', '4d@1:0', '4d@1:-5', '@1'):
            with self.assertRaises(SystemExit, msg=bad):
                drive.key_option(bad)
        self.assertEqual(drive.key_option('4d@0:300'), ('4d', 0.0, 300))

    def test_entry_outcome_and_target(self):
        rows = ['[ 1.0 s] RANGE mode 7 (content id 4242) made current',
                '[ 9.0 s] RUNNING: the mission runs (row 0, difficulty 1, mode 7, content id 4242)']
        how = drive.entry_outcome(rows, 0)
        self.assertEqual(how, ('entered', {'row': 0, 'difficulty': 1, 'mode': 7, 'content': 4242, 'range_mode': 7}))
        self.assertIsNone(drive.entry_outcome(rows, 1), 'RUNNING is the first entry only')
        self.assertEqual(drive.entry_outcome(["[ 2.0 s] SCRIPT HQMain: the pack's mode not entered, the menu as is"],
                                             1)[0], 'failed')
        (self.plugins / 'EDF6VehicleCrew.ini').write_text('[VehicleCrew]\nTestRangeContent=4242\nEDF41Content=50\n')
        self.assertEqual(drive.mission_target(self.game, 'range'), (0, 4242))
        self.assertEqual(drive.mission_target(self.game, 'range:4'), (4, 4242))
        self.assertEqual(drive.mission_target(self.game, 'edf41mp02:3'), (3, 52))
        self.assertEqual(drive.mission_target(self.game, 'M001'), (1, 0))
        self.assertEqual(drive.mission_target(self.game, 'RM015'), (13, 0))
        self.assertEqual(drive.mission_target(self.game, 'RM034A'), (62, 0))
        with patch.object(drive, '_session') as session:
            self.assertEqual(drive.run(self.game, 'RM034_typo', 3, 0, None), 1)
            session.assert_not_called()
        self.assertIsNone(drive.entry_mismatch(how[1], 0, 1, 4242))
        self.assertIn('difficulty 1, not 3', drive.entry_mismatch(how[1], 0, 3, 4242))
        self.assertIn('content id 4242, not 0', drive.entry_mismatch(how[1], 0, 1, 0))
        self.assertIn('mode 8, not the 7', drive.entry_mismatch(dict(how[1], mode=8), 0, 1, 4242))

class ReplaceOpenTest(unittest.TestCase):
    def test_keys_file_replaced_while_the_autopilot_reads_it(self):
        # The autopilot's poll opens the keys file (FILE_SHARE_DELETE) every few ms: os.replace refused it then
        # (WinError 5) and the run stopped with the game left running (2026-11-26).
        from ctypes import wintypes as wt
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.CreateFileW.restype = wt.HANDLE
        kernel.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
        kernel.CloseHandle.argtypes = [wt.HANDLE]
        with tempfile.TemporaryDirectory() as d:
            keys = Path(d) / 'EDF6Autopilot.keys'
            keys.write_text('0d')
            reader = kernel.CreateFileW(str(keys), 0x80000000, 7, None, 3, 0, None)
            try:
                Path(str(keys) + '.tmp').write_text('10c 112')
                drive.replace_open(str(keys) + '.tmp', str(keys))
            finally:
                kernel.CloseHandle(reader)
            self.assertEqual(keys.read_text(), '10c 112')
            self.assertFalse(Path(str(keys) + '.tmp').exists())

    def test_command_renamed_over_the_one_the_plugin_is_taking(self):
        # The plugin's PollCommand opens the command file to delete it when closed (autopilot.cpp): a command
        # replace_open renames over it meanwhile is another file, still there for the next poll, where os.replace
        # was refused (WinError 5) and the old read-then-DeleteFileW deleted it unread.
        from ctypes import wintypes as wt
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        kernel.CreateFileW.restype = wt.HANDLE
        kernel.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
        kernel.CloseHandle.argtypes = [wt.HANDLE]
        with tempfile.TemporaryDirectory() as d:
            cmd = Path(d) / 'EDF6Autopilot.cmd'
            cmd.write_text('next M001 1')
            # GENERIC_READ | DELETE, every share mode, OPEN_EXISTING, FILE_FLAG_DELETE_ON_CLOSE
            taking = kernel.CreateFileW(str(cmd), 0x80000000 | 0x00010000, 7, None, 3, 0x04000000, None)
            self.assertNotEqual(taking, wt.HANDLE(-1).value)
            try:
                Path(str(cmd) + '.tmp').write_text('quit')
                drive.replace_open(str(cmd) + '.tmp', str(cmd))
            finally:
                kernel.CloseHandle(taking)
            self.assertEqual(cmd.read_text(), 'quit')
            self.assertFalse(Path(str(cmd) + '.tmp').exists())


if __name__ == '__main__':
    unittest.main()
