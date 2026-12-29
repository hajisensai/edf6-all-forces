# Strict passive knockdown evidence, independent of any installed mission.
from contextlib import contextmanager, redirect_stdout
import io
import json
from pathlib import Path
import tempfile
from unittest.mock import patch
import sys
import unittest

sys.path.insert(0,str(Path(__file__).resolve().parent/'autopilot'))
import streamworld_recovery_run as run  # noqa: E402
from streamworld_recovery_run import analyze  # noqa: E402


PILOT = '''CYCLE armed: leave and enter again 1 times
CYCLE 0/1 entered: the mission runs (row 5)
CYCLE result=2 ABORT
CYCLE 1/1 left: Result_Offline skipped
CYCLE done: left and entered again 1 times'''


def line(tag,t,down):
    return (f'[01:00:01.100] SWRECOVER {tag} ms={t} same=1 verified=18 mode1={0 if down else 18} '
            f'mode4={18 if down else 0} joined={18 if down else 0} queued=0 instances={0 if down else 18} '
            f'fallen={int(down)} support={int(not down)} hp={500 if tag=="ready" else 380} max=500 '
            'loss=120 hit_ms=1001 down_ms=1020 active_steps=7 moving_steps=4 speed=3.5 relative_m=0.048 '
            'standing_steps=20 stable_ms=325')


class RecoveryTest(unittest.TestCase):
    def test_temporary_profile_lock_and_permanent_denial(self):
        launch=run.allforces_launch
        original=launch.os.rename
        for code in (5,32,33,87):
            with self.subTest(code=code), tempfile.TemporaryDirectory() as folder:
                root=Path(folder)
                regular,isolated=root/'Mods',root/'Mods-AllForces'
                for path in (regular,isolated):
                    path.mkdir()
                    (path/'content').write_text(path.name,encoding='ascii')
                attempts=[]
                def move(a,b):
                    if Path(a)==isolated:
                        attempts.append(code)
                        if len(attempts)==1 or code in (33,87):
                            exc=PermissionError('locked')
                            exc.winerror=code
                            raise exc
                    return original(a,b)
                with patch.object(launch.os,'rename',side_effect=move),patch.object(launch.time,'sleep') as wait:
                    if code in (33,87):
                        with self.assertRaises(PermissionError):
                            launch.mount(folder)
                        self.assertEqual(wait.call_count,5 if code==33 else 0)
                    else:
                        with launch.mounted(folder):
                            self.assertEqual((regular/'content').read_text('ascii'),isolated.name)
                        self.assertEqual(wait.call_count,1)
                self.assertFalse(launch.is_mounted(folder))
                self.assertFalse((root/launch.BACKUP_DIR).exists())
                for path in (regular,isolated):
                    self.assertEqual((path/'content').read_text('ascii'),path.name)

    def test_profile_rename_aborts_on_directory_replacement(self):
        launch=run.allforces_launch
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder)
            regular,isolated=root/'Mods',root/'Mods-AllForces'
            regular.mkdir()
            error=PermissionError('locked')
            error.winerror=5
            rename=launch.os.rename
            def replace(_):
                rename(regular,root/'old')
                regular.mkdir()
            with patch.object(launch.os,'rename',side_effect=error) as move,patch.object(launch.time,'sleep',side_effect=replace):
                with self.assertRaises(PermissionError):
                    launch._rename_profile(str(regular),str(isolated))
                self.assertEqual(move.call_count,1)
            self.assertTrue((root/'old').is_dir() and regular.is_dir())
            self.assertFalse(isolated.exists())

    def test_profiles(self):
        # Only use fake profiles in this temporary directory. Exercise
        # the real test_mount and restore paths with no launcher.
        with tempfile.TemporaryDirectory() as folder:
            root=Path(folder)
            crew,pilot=root/'crew.dll',root/'pilot.dll'
            crew.write_bytes(b'probe')
            pilot.write_bytes(b'pilot')
            normal=root/'Mods'
            normal.mkdir()
            (normal/'other').write_bytes(b'untouched')
            (root/'ModLoader.ini').write_bytes(b'[ModLoader]\r\nLoadPlugins=False\r\n')
            isolated=root/'Mods-AllForces'
            plugins=isolated/'Plugins'
            plugins.mkdir(parents=True)
            (plugins/'EDF6VehicleCrew.dll').write_bytes(b'release')
            ini=plugins/'EDF6VehicleCrew.ini'
            ini.write_text('[VehicleCrew]\nTestRangeContent=68\n',encoding='utf-8-sig')
            mission=isolated/'MISSION'/run.KEY
            mission.mkdir(parents=True)
            (isolated/'MISSION/MISSIONLIST_EDF6TR.OFFLINE.LIST.SGO').write_bytes(b'list')
            for name in run.EXPECTED:
                (mission/name).write_bytes(name.encode())
            expected={name:run.digest(mission/name) for name in run.EXPECTED}
            table=[None]*5+[[5.,'app:/Mission/'+run.KEY,run.KEY]]
            report={'problems':[]}
            leased=[]

            @contextmanager
            def lease(game,label):
                self.assertEqual(folder,game)
                leased.append(label)
                try:
                    yield
                finally:
                    self.assertFalse(run.allforces_launch.is_mounted(game))
                    leased.pop()

            with patch.object(run.sgo,'load',return_value={'table':table}), patch.object(run,'EXPECTED',expected), \
                    patch.object(run.drive,'game_pids',return_value=[]), patch.object(run.drive.gamelease,'lease',lease), \
                    patch.object(run.drive,'run',side_effect=AssertionError('never launch')):
                def check():
                    return run.preflight(folder,crew,pilot)

                with patch.object(run.drive,'test_mount',side_effect=AssertionError('read-only')):
                    self.assertEqual(check(),isolated)
                self.assertFalse(leased)
                with self.assertRaisesRegex(ValueError,'withdraw'), run._mounted_profile(folder,crew,pilot,report) as mods:
                    self.assertTrue(leased)
                    self.assertEqual(mods,normal)
                    self.assertTrue(run.allforces_launch.is_mounted(folder))
                    self.assertFalse((normal/'other').exists())
                    raise ValueError('withdraw')
                self.assertTrue(report['profile_restored'])
                self.assertEqual(report['problems'],[])
                self.assertEqual((normal/'other').read_bytes(),b'untouched')
                self.assertEqual((root/'ModLoader.ini').read_bytes(),b'[ModLoader]\r\nLoadPlugins=False\r\n')
                with run._mounted_profile(folder,crew,pilot,report) as mods:
                    self.assertEqual(check(),normal)
                self.assertTrue(report['profile_restored'])
                # Exercise the whole archive path, including a rotation,
                # with a fake driver and an isolated copy of a dummy save.
                saves=root/run.save_backup.SAVES
                saves.mkdir()
                (saves/'MAIN.GST').write_bytes(b'save')
                (plugins/'EDF6VehicleCrew.log').write_bytes(b'older session\r\n')
                first=b'[10:00:00.120] SWRECOVER requested read_only=1\r\n'
                second=b'[10:00:02.000] SWBONES state raw4=18 joined=18\r\n[10:00:03.100] SWRECOVER incomplete reason=scene_ended\r\n'

                def fake_driver(game,mission,diff,timeout,keep,**opts):
                    self.assertEqual((game,mission,diff),(folder,'range:5',0))
                    self.assertEqual(opts['extra'],('probe swshift recovery',))
                    self.assertFalse(opts['nudge'] or opts['audible'])
                    self.assertTrue(leased)
                    self.assertTrue(run.allforces_launch.is_mounted(folder))
                    active=Path(run.perfrun.plugin_log(game))
                    with active.open('ab') as f:
                        f.write(first)
                    active.rename(str(active)+'.1')
                    active.write_bytes(second)
                    Path(keep).write_text(PILOT,encoding='utf-8')
                    return 0

                out=root/'results'
                argv=['recovery',str(out),'--crew',str(crew),'--autopilot',str(pilot),'--run']
                with patch.object(run.drive,'run',fake_driver), patch.object(run.gamedir,'find_or_dev',return_value=folder), \
                        patch.object(run.save_backup,'save_root',return_value=folder), patch.object(sys,'argv',argv), \
                        redirect_stdout(io.StringIO()):
                    self.assertEqual(run.main(),1)
                result=json.loads((out/'recovery.json').read_bytes())
                self.assertEqual((out/'vehiclecrew.log').read_bytes(),first+second)
                self.assertIn('incomplete observation: scene_ended',result['problems'])
                self.assertEqual(result['states'][0]['raw4'],18)
                self.assertTrue(result['saves_unchanged'] and result['files_restored'] and result['profile_restored'])
                self.assertEqual((out/'save-before/MAIN.GST').read_bytes(),b'save')
                self.assertFalse(result['verified'])
                self.assertEqual(result['blast_mode'],'default')
                self.assertEqual(result['default_recoveries']+result['stock_recoveries'],0)
                table[5][1]='app:/Mission/WRONG'
                self.assertRaises(RuntimeError,check)
                table[5][1]='app:/Mission/'+run.KEY
                (plugins/run.drive.LOADOUT).write_bytes(b'unsafe')
                self.assertRaises(RuntimeError,check)
                (plugins/run.drive.LOADOUT).unlink()
                ini.write_text('[VehicleCrew]\nTestRangeContent=680\n',encoding='utf-8')
                self.assertRaises(RuntimeError,check)
                ini.write_text('[VehicleCrew]\nTestRangeContent=68\n',encoding='utf-8')
                normal.rename(root/'other-profile')
                isolated.rename(normal)
                with run._mounted_profile(folder,crew,pilot,report) as mods:
                    self.assertEqual(mods,normal)
                    self.assertFalse(run.allforces_launch.is_mounted(folder))
                self.assertTrue(report['profile_restored'])
                isolated.mkdir()
                # Never mix a broken profile with a complete legacy install.
                self.assertRaises(RuntimeError,check)

    def test_controls(self):
        rows = [line('ready',1,False),line('fallen',1020,True),line('motion',1080,True),
                line('rising',2500,False),line('recovered',2825,False),
                '[01:00:01.500] PERFCOMBAT frames=30 enemies=2 rounds_player=0 enemy_hits=1']
        text='\n'.join(rows)
        self.assertTrue(analyze(text,PILOT)['verified'])
        self.assertEqual(run._settings(True),run._settings(False)+('ExplosionModel=0',))
        self.assertFalse(any(k.startswith('ExplosionModel=') for k in run._settings(False)))
        for stock in [False,True]:
            switch=int(not stock)
            mode='stock' if stock else 'default'
            state=f'SWBONES state ExplosionModel={switch} effective={switch} gravity_ready=1'
            sample='BLASTWAVE installed: loaded\n'+state+'\n'+text
            report=analyze(sample,PILOT,stock_blast=stock)
            self.assertTrue(report['verified'])
            self.assertEqual(report['blast_mode'],mode)
            self.assertFalse(analyze(sample,PILOT,stock_blast=not stock)['verified'])
            for bad in [sample.replace('gravity_ready=1','gravity_ready=0'),sample.replace(state,''),
                        sample.replace('BLASTWAVE installed:',''),sample+'\n'+state.replace(f'effective={switch}',f'effective={1-switch}')]:
                self.assertFalse(analyze(bad,PILOT,stock_blast=stock)['verified'])
        for good,bad in [('same=1','same=0'),('verified=18','verified=17'),('mode4=18','mode4=17'),
                         ('queued=0','queued=1'),('moving_steps=4','moving_steps=1'),('relative_m=0.048','relative_m=0'),
                         ('stable_ms=325','stable_ms=110'),('max=500','max=700'),('hp=380','hp=500'),
                         ('rounds_player=0','rounds_player=1'),('enemy_hits=1','enemy_hits=0'),
                         ('[01:00:01.500]','[01:00:10.500]'),('SWRECOVER rising','other rising')]:
            self.assertFalse(analyze(text.replace(good,bad,1 if good=="max=500" else -1),PILOT)['verified'],good)
        self.assertFalse(analyze(text,PILOT.replace('ABORT','CLEAR'))['verified'])
        self.assertFalse(analyze(text,PILOT.replace('Result_Offline skipped','not verified'))['verified'])
        self.assertFalse(analyze(text+'\nSWRECOVER incomplete reason=identity',PILOT)['verified'])


if __name__=='__main__':
    unittest.main()
