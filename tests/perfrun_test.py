"""tools/perfrun.py and tools/perf_report.py, offline (no game):
  - testrange/gen.py write_scenario rewrites only the range mission's own files, keeping the originals on disk (outside
    the game folder) so a run that dies loses nothing, and restore_scenario puts them back byte for byte (a file that
    was not there is removed again); it refuses, before writing anything, when the range is not installed, the waves'
    enemy is not one the range knows, a generated SGO the plan spawns is not in Mods, or an earlier run's originals
    are still kept (a second write would take the first one's scenario for the original); a copy of the originals
    that fails leaves no half backup (the next run goes ahead);
  - perfrun's scenarios: grand is the grand battle, swarm's fields reach the waves, a stock mission has no plan;
  - perf_report reads the plugin's PERF rows only inside the window (both row formats), sums GPU engines per type, and
    tells the game thread by System::update on its stack, labels a plugin hook below a phase by its outermost
    plugin frame (not the phase's own time) and ranks the plugin's functions by inclusive and self samples;
  - drive.run's `during` ends the stay as soon as it returns (the loop condition, read from the source).
  - the measurement probes' rows (made from the plugin's own format strings): frames and steps, the frame split and
    its n = 0 floor, the render thread, the channels, SLOW FRAME and the samples inside one by QPC, the mission entries
    cold and warm, PresentMon, EDF6Coop STATS; the thread roles and phase buckets; perfrun's --cycle and --presentmon;
    the object census and PERF VISIBLE, metrics.json, the scaling table (slope per 1000 enemies, log-log exponent).
  - legs (several scenarios in one launch): the positional arguments with their key= / warm= / diff=, each leg's
    warm-up, its `next` command, the autopilot's NEXT rows, the launch's logs cut a leg each (past midnight too),
    gen.rewrite_scenario keeping the first originals, one launch of three legs with drive.run faked (the range written
    once before the launch, rewritten for the later range leg, put back once; the keys timed from the leg's entry; a
    leg that never comes in ends the run), and summary.md's row a leg.
  - --flip (an A/B in one launch): stay legs with no `next` and no stack window, each one's ini over the launch's,
    the variants in run.json, flip_table's means; drive.replace_placed's rewrite still put back byte for byte.
Exit code 1 when one fails.
"""
from __future__ import annotations

import contextlib
import inspect
import io
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import busy_gate  # noqa: E402
import gen  # noqa: E402

os.environ['EDF6_LIVE_HERE'] = '1'    # its games are fakes: where real ones run is live_place_test.py's
import perf_report  # noqa: E402
import perfrun  # noqa: E402

failures: list[str] = []


def check(ok: bool, what: str) -> None:
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


def scenario_files() -> None:
    with tempfile.TemporaryDirectory() as root, tempfile.TemporaryDirectory() as queues:
        os.environ['EDF6_QUEUE_DIR'] = queues
        out = gen.mission_dir(root, gen.RANGE_MISSION)
        os.makedirs(out)
        with open(os.path.join(out, 'MISSION.AC'), 'wb') as f:
            f.write(b'old script')
        with open(os.path.join(out, gen.MARKER), 'wb') as f:
            f.write(b'marker')
        saved = {k: getattr(gen, k) for k in ('installed', 'Game', '_range_files', 'without_missing', 'has_mission_setup')}
        written = []

        def fake_write(game_root, game, mission, site, text, points):
            written.append(mission)
            for name, data in (('MISSION.AC', text.encode()), ('MISSION.RMPA', points), ('MISSION.JSON', b'{}'),
                               (gen.MARKER, b'marker')):
                with open(os.path.join(gen.mission_dir(game_root, mission), name), 'wb') as f:
                    f.write(data)
        gen.installed = lambda game_root: True
        gen.Game = lambda game_root: None
        gen.without_missing = lambda game_root, plan, *, installed_only=False: (plan, [])
        gen.has_mission_setup = lambda game, name: True
        gen._range_files = lambda game_root, game, plan: ('new script', b'points', [], False)
        real_write, gen._write_mission = gen._write_mission, fake_write
        try:
            plan = gen.Plan()
            plan.vehicles = {}
            plan.waves.enabled = False
            gen.write_scenario(root, plan)
            check(written == [gen.RANGE_MISSION], 'write_scenario writes the range mission only')
            backup = gen.scenario_backup(root)
            check(os.path.isdir(backup) and not os.path.abspath(backup).startswith(os.path.abspath(root)),
                  'the originals are kept on disk, outside the game folder')
            with open(os.path.join(backup, 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'old script', 'the kept original is the old script')
            written.clear()
            try:
                gen.write_scenario(root, plan)
                check(False, 'a second write while the originals are kept is refused')
            except RuntimeError:
                check(not written, 'a second write while the originals are kept is refused, before writing')
            with open(os.path.join(out, 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'new script', 'the new script is in place during the run')
            check(gen.restore_scenario(root), 'restore reports it put the files back')
            with open(os.path.join(out, 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'old script', 'restore puts the old script back byte for byte')
            check(not os.path.exists(os.path.join(out, 'MISSION.RMPA')), 'restore removes a file that was not there')
            check(sorted(os.listdir(out)) == sorted(['MISSION.AC', gen.MARKER]), 'nothing else left in the folder')
            check(not os.path.exists(backup) and not gen.restore_scenario(root), 'the kept originals go once restored')
            # a copy that fails while keeping the originals: no half backup left, nothing written, the next run goes
            real_copy = gen.shutil.copy2

            def failing_copy(src, dst, *a, **k):
                raise OSError('disk full')
            gen.shutil.copy2 = failing_copy
            written.clear()
            try:
                gen.write_scenario(root, plan)
                check(False, 'a failed copy of the originals is raised')
            except OSError:
                check(not written, 'a failed copy of the originals writes nothing')
            finally:
                gen.shutil.copy2 = real_copy
            check(not os.path.exists(backup) and not os.path.exists(backup + '.tmp'),
                  'a failed copy of the originals leaves no half backup')
            gen.write_scenario(root, plan)
            check(written == [gen.RANGE_MISSION] and os.path.isfile(os.path.join(backup, 'absent.json')),
                  'the run after a failed copy goes ahead with a whole backup')
            check(gen.restore_scenario(root), 'and is restored')
            with open(os.path.join(out, 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'old script', 'the old script back after the failed copy and the next run')
            written.clear()
            bad = gen.Plan()
            bad.vehicles = {}
            bad.waves.enemy = 'giantant1'
            try:
                gen.write_scenario(root, bad)
                check(False, 'an enemy the range does not know is refused')
            except RuntimeError:
                check(not written and not os.path.exists(backup), 'an enemy the range does not know is refused, '
                      'before writing')
            # refusals, nothing written
            gen.installed = lambda game_root: False
            written.clear()
            try:
                gen.write_scenario(root, plan)
                check(False, 'refuses on a range that is not installed')
            except RuntimeError:
                check(not written, 'refuses on a range that is not installed, before writing')
            gen.installed = lambda game_root: True
            jet = next(iter(gen.JETS))
            plan.friends = {jet: 1}
            spawned = gen.spawned(plan) & (gen.DERIVED.keys() | gen.JETS.keys())
            if spawned:
                try:
                    gen.write_scenario(root, plan)
                    check(False, 'refuses when a generated SGO the plan spawns is not in Mods')
                except RuntimeError:
                    check(not written, 'refuses when a generated SGO is missing, before writing')
        finally:
            gen._write_mission = real_write
            for k, v in saved.items():
                setattr(gen, k, v)


def scenarios() -> None:
    check(perfrun.plan_for('M001') is None and perfrun.plan_for('17') is None, 'a stock mission has no range plan')
    check(perfrun.plan_for('grand').scenario == gen.GRAND, 'grand is the grand battle')
    p = perfrun.plan_for('swarm:giantspider01:30:200:0.5')
    check((p.waves.enemy, p.waves.per_wave, p.waves.max_alive, p.waves.level) == ('giantspider01', 30, 200, 0.5)
          and p.waves.enabled, "swarm's fields reach the waves")
    p = perfrun.plan_for('swarm')
    check((p.waves.enemy, p.waves.per_wave, p.waves.max_alive) == ('giantant01', 25, 160), 'swarm defaults')
    p = perfrun.plan_for('blast')
    check(p.waves.max_alive == 300 and p.friends.get('edf6tr_katyusha_mission') == 2 and p.squads == 4,
          'blast: 300 ants against tanks, rockets and artillery')
    p = perfrun.plan_for('horde::30')
    check((p.waves.enemy, p.waves.per_wave, p.waves.max_alive) == ('giantant01', 30, 400),
          "horde: a field given after it overrides the preset's, the rest stay")
    p = perfrun.plan_for('stress:100')
    check((p.waves.max_alive, p.waves.per_wave, p.squads) == (16000, 400, 300)
          and p.friends == perfrun.PRESETS['blast'][1],
          'stress:100: a hundred times the enemies, waves at most 400, blast shelling them, squads capped')
    check(perfrun.plan_for('stress:10').squads == 30, 'stress: 3*N squads below the cap')
    check(perfrun.plan_for('stress:1:giantspider01').waves.enemy == 'giantspider01' and
          perfrun.stress_fields(1)[2] == 40.0 and perfrun.stress_fields(100)[2] == 90.0, 'stress: its enemy, its warm-up')
    bench_scenario()
    for name, (wave, friends, _) in perfrun.PRESETS.items():
        check(wave.split(':')[0] in {s for s, _, _ in gen.ENEMIES} and all(f in gen.DERIVED or f in gen.JETS or
              f.startswith('vehicle') for f in friends), f'preset {name}: an enemy and friends the range knows')


def bench_scenario() -> None:
    """bench:E[:S[:ENEMY]]: the pinned population (gen.BENCH) -- its plan, its script (mortal 1000x-HP enemies, the refill to E),
    its warm-up counted from E reached, and the readiness rule (E reached, or a count that stopped rising)."""
    import re
    import rmpa
    p = perfrun.plan_for('bench:2000')
    check(p.scenario == gen.BENCH and (p.waves.enemy, p.waves.max_alive, p.waves.per_wave) ==
          ('giantant01', 2000, gen.BENCH_BATCH) and not p.vehicles and not p.friends
          and p.squads * 6 >= perfrun.BENCH_SOLDIERS > (p.squads - 1) * 6,
          'bench:E: E enemies, the default soldiers in squads of six, no vehicles')
    p = perfrun.plan_for('bench:500:60:giantspider01')
    check((p.waves.max_alive, p.squads, p.waves.enemy) == (500, 10, 'giantspider01'), 'bench:E:S:ENEMY reach the plan')
    check(perfrun.plan_for('bench:100:7').squads == 2, 'bench: S rounded up to whole squads')
    check(perfrun.is_range('bench:500') and perfrun.warm_for('bench:500', None) == perfrun.BENCH_SETTLE
          and perfrun.warm_for('bench:500', 9.0) == 9.0, 'bench is a range leg, warmed BENCH_SETTLE after E')
    check(perfrun.population_want(p) == 500 and perfrun.population_want(perfrun.plan_for('stress:1')) == 1
          and perfrun.population_want(None) == 1, 'bench waits for E enemies, the other waves for the first')
    for bad in ('bench:0', 'bench:10:-6'):
        try:
            perfrun.plan_for(bad)
            check(False, f'{bad} refused')
        except ValueError:
            check(True, f'{bad} refused')
    ready = perfrun.population_ready
    check(ready([(0.0, 10), (5.0, 500)], 500, 5.0) and not ready([(0.0, 10), (5.0, 400)], 500, 10.0)
          and ready([(0.0, 10), (5.0, 400), (40.0, 400)], 500, 40.0) and not ready([(0.0, 0)], 500, 99.0)
          and ready([(0.0, 1)], 1, 0.0) and not ready([(0.0, 0)], 1, 99.0),
          'population_ready: E reached, or a live count not risen for BENCH_PLATEAU s; never an empty one')
    points = [rmpa.Point('プレイヤー', (0.0, 0.0, 0.0), (0.0, 0.0, 1.0))] + [
        rmpa.Point(f'p{x}_{z}', (x * 25.0, 0.0, z * 25.0), (0.0, 0.0, 1.0))
        for x in range(-20, 21) for z in range(-20, 21) if (x, z) != (0, 0) and x * x + z * z <= 400]
    plan = perfrun.plan_for('bench:3000:12')
    text = gen.script(plan, gen.layout(points, gen.small_count(plan), gen.far_reserved(plan)))
    squads = re.findall(r'CreateFriendSquad\([^;]*;', text)
    check(len(squads) == 2 and all(s.endswith('.SetTeamDamageAdjust_Squad(TEAM_ID_ENEMY, 0.0)'
                                              '.SetAutoResurrectionSquad(true);') for s in squads),
          'bench script: its squads take no damage from the enemy and come back')
    check('SetObjectInvincible(GetPlayerObject(0), true);' in text, 'bench script: the player invincible')
    groups = re.findall(r'CreateEnemyGroup\([^;]*;', text)
    check(len(groups) == 1 and 'SetInvincible' not in text and '"app:/object/giantant01.sgo"' in groups[0]
          and f', {gen.BENCH_SPREAD:.0f}, ' in groups[0]
          and f', {gen.BENCH_ENEMY_LEVEL:.2f}, true);' in groups[0] and gen.BENCH_ENEMY_LEVEL >= 100.0,
          'bench script: one refill call, its groups mortal but BENCH_ENEMY_LEVEL tough, spread BENCH_SPREAD')
    check(plan.waves.level == gen.BENCH_ENEMY_LEVEL, 'bench plan: the enemies at BENCH_ENEMY_LEVEL')
    check('int slots = 3000 - int(GetTeamObjectCount(TEAM_ID_ENEMY));' in text
          and f'slots < {gen.BENCH_BATCH} ? slots : {gen.BENCH_BATCH}' in text and 'CreateFriend(' not in text
          and 'CreateVehicle2(' not in text, 'bench script: the refill tops up to E, BENCH_BATCH a call, no vehicles')
    check(text == gen.script(plan, gen.layout(points, gen.small_count(plan), gen.far_reserved(plan))),
          'bench script: the same every time (spots in a fixed order)')
    plain = perfrun.plan_for('stress:1')
    plain_text = gen.script(plain, gen.layout(points, gen.small_count(plain), gen.far_reserved(plain)))
    check('SetInvincible' not in plain_text and 'SetTeamDamageAdjust' not in plain_text,
          'stress is unchanged: its enemies and soldiers die')


def report_parsing() -> None:
    with tempfile.TemporaryDirectory() as d:
        t0 = time.mktime((2026, 11, 7, 13, 0, 0, 0, 0, -1))
        log = os.path.join(d, 'vehiclecrew.log')
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[13:00:04.000] PERF 300 frames: mean 16.7 ms (60 fps), worst 20.0 ms, 1 over 20 ms, 0 over 33 ms\n'
                    '[13:00:15.000] PERF 300 frames: mean 16.7 ms (60 fps), worst 30.0 ms, 6 over 20 ms, 0 over 33 ms\n'
                    '[13:00:20.000] PERF 200 frames: mean 25.0 ms (40 fps), worst 50.0 ms, 50 over 20 ms, 3 over 33 ms\n'
                    '[13:00:40.000] PERF 300 frames: mean 16.7 ms (60 fps), worst 99.0 ms, 9 over 20 ms, 9 over 33 ms\n')
        rows = perf_report.read_perf(log, (t0 + 10, t0 + 20))
        check([r[1] for r in rows] == [300, 200], 'PERF rows inside the window only')
        s = perf_report.frame_summary(rows)
        check(abs(s['mean_ms'] - (300 * 16.7 + 200 * 25.0) / 500) < 1e-9 and abs(s['over20_pct'] - 56 / 500 * 100) < 1e-9
              and s['over33'] == 3, 'frame summary weights the rows by frames')
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[13:00:15.000] PERF 301 frames: mean 16.7 ms (60 fps), worst 33.3 ms, 0 over 33 ms\n')
        s = perf_report.frame_summary(perf_report.read_perf(log, (t0 + 10, t0 + 20)))
        check(s['frames'] == 301 and s['over20_pct'] is None, 'an older build without "over 20 ms" still reads')
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[13:00:04.000] PERF OBJECTS enemies 9999, player team 1, friends 1\n'
                    '[13:00:15.000] PERF OBJECTS enemies 1000, player team 40, friends 300\n'
                    '[13:00:20.000] PERF OBJECTS enemies 2000, player team 40, friends 280\n')
        o = perf_report.read_objects(log, (t0 + 10, t0 + 20))
        check(o == {'enemies': (1500, 2000), 'player team': (40, 40), 'friends': (290, 300)},
              'PERF OBJECTS: mean and max in the window only')
        check(perf_report.read_objects(os.path.join(d, 'none.log'), (t0, t0 + 1)) == {}, 'no log: no objects')
        gpu = os.path.join(d, 'gpu.csv')
        with open(gpu, 'w', encoding='utf-8') as f:
            f.write('"time","\\\\H\\GPU Engine(pid_1_luid_0_phys_0_eng_0_engtype_3D)\\Utilization Percentage",'
                    '"\\\\H\\GPU Engine(pid_1_luid_0_phys_0_eng_1_engtype_3D)\\Utilization Percentage",'
                    '"\\\\H\\GPU Engine(pid_1_luid_0_phys_0_eng_2_engtype_Copy)\\Utilization Percentage"\n'
                    '"t1","40","10","0"\n"t2","60","30","0"\n')
        g = perf_report.gpu_summary(gpu)
        check(abs(g['3D'][0] - 50) < 1e-9 and 'Copy' not in g,
              'GPU: the busiest engine of a type per sample (as Task Manager), idle types left out')
        # a game thread: System::update on most stacks
        img = perf_report.Image.__new__(perf_report.Image)
        img.names = {}
        img.pdata = [(0x500000, 0x500100), (perf_report.SYSTEM_UPDATE, perf_report.SYSTEM_UPDATE + 0x1000)]
        img.starts = [b for b, _ in img.pdata]
        img.slot_class = {0x500000: 'GiantAnt#5'}
        stacks = [['ntdll.dll+10', 'EDF.dll+500010', f'EDF.dll+{perf_report.SYSTEM_UPDATE + 0x700:x}']] * 30
        check(perf_report.thread_role(img, stacks).startswith('game thread'), 'the game thread is told by System::update')
        lines = perf_report.phases(img, stacks, 10)
        check(any('object_update' in x for x in lines) and any('GiantAnt#5' in x for x in lines),
              'game thread samples land in their phase with the class below')
        # a plugin hook on a vtable slot, called by the ai_update loop: the plugin's time, by its outermost frame
        # (unsymbolized here: no DLL at hand, so the frame's own RVA)
        ai = f'EDF.dll+{perf_report.SYSTEM_UPDATE + 0x400:x}'
        hooked = ([['ntdll.dll+20', 'EDF6VehicleCrew.dll+2000', 'EDF6VehicleCrew.dll+1000', ai, 'EDF6.exe+10']] * 6 +
                  [['EDF.dll+500010', 'EDF6VehicleCrew.dll+1000', ai]] * 3 + [['ntdll.dll+20', ai]])
        lines = perf_report.phases(img, hooked, 10)
        check(any('ai_update' in x for x in lines) and any(x.strip() == '-  90.0% [plugin] EDF6VehicleCrew.dll+1000'
                                                           for x in lines),
              'a plugin hook below a phase is labelled by its outermost frame, also when it calls back into EDF.dll')
        check(any(x.strip() == '-  10.0% (in the phase itself / system code)' for x in lines),
              'only system code below the phase stays the phase\'s own')
        check(not perf_report.is_plugin('EDF6.exe+10') and perf_report.is_plugin('EDF6VehicleCrew.dll+1'),
              'EDF6.exe is not a plugin')
        fl = perf_report.plugin_functions(perf_report.Plugins(None), hooked, 10, 20.0)
        check('-  90.0%  18.00 ms/frame EDF6VehicleCrew.dll+1000 (self 0.0%)' in fl and
              '-  60.0%  12.00 ms/frame EDF6VehicleCrew.dll+2000 (self 60.0%)' in fl,
              'plugin functions: inclusive and self shares, ms of a frame; EDF.dll work they call is not their self')
        check(perf_report.Plugins(os.path.join(d, 'gone.dll')).dll is None, 'a DLL no longer there is not resolved')
        check(perf_report.short_name("crew::`anonymous namespace'::ThinkHook<0>") == 'crew::ThinkHook<0>',
              'PDB names lose the anonymous namespace')
        long_ = 'x' * 85
        check(perf_report.short_name(long_ + '::operator<') == long_ + '::operator<' and
              perf_report.short_name(f'std::unique_ptr<{long_}>::operator->') == 'std::unique_ptr<...>::operator->' and
              perf_report.short_name(f'f<{long_}>::g<int>') == 'f<...>' and
              perf_report.short_name(f'{long_}::operator>><int>') == f'{long_}::operator>><...>',
              "a long name's template arguments fold; an operator's own < > are not brackets")
        src = os.path.join(d, 'old.dll')   # --dll old.dll: perfrun installs it as EDF6VehicleCrew.dll
        with open(src, 'wb') as f:
            f.write(b'MZ')
        check(perf_report.Plugins(src, 'not its sha').dll is None and
              perf_report.Plugins(src, perf_report.file_sha256(src)).dll == src,
              'the DLL is resolved only when it is the file the run placed (sha256)')
        opened = []
        real_image = perf_report.Image
        perf_report.Image = lambda path, classes=True, names=True: opened.append(path) or None
        try:
            plug = perf_report.Plugins(src)
            plug.func('EDF6VehicleCrew.dll+1000', True)
            plug.func('old.dll+1000', True)
            plug.func('EDF6AutoTurret.dll+1000', True)
        finally:
            perf_report.Image = real_image
        check(opened == [src], "a renamed --dll is resolved under perfrun's install name, other modules are not")
        run = os.path.join(d, 'run')
        os.makedirs(run)
        with open(os.path.join(run, 'run.json'), 'w') as f:
            json.dump({'scenario': 'x', 'variant': 'A', 'windows': {'cpu': [t0 + 10, t0 + 20]}}, f)
        with open(os.path.join(run, 'vehiclecrew.log'), 'w') as f:
            f.write('[13:00:15.000] PERF 300 frames: mean 16.7 ms (60 fps), worst 30.0 ms, 6 over 20 ms, 0 over 33 ms\n')
        with open(os.path.join(run, 'cpu.txt'), 'w') as f:
            f.write('C 1 5000\nC total 5000\n')
        failed = os.path.join(d, 'failed')
        os.makedirs(failed)
        with open(os.path.join(failed, 'run.json'), 'w') as f:
            json.dump({'scenario': 'x', 'variant': 'B'}, f)
        t = perf_report.ab_table([run, failed])
        check('| A | run | 16.70 | n/a (counted steps) | 2.00% | 0 | 30.0 | 50 |' in t, 'the A/B table row (an older build: no steps a frame)')
        check('| AutoTurret |' in t, "the A/B table shows each round's AutoTurret")
        check('| B | failed | not sampled |' in t, 'a round without samples is a row, not a crash')
        check('D3D11' not in t, 'older A/B runs default to recording off')
        with open(os.path.join(failed, 'run.json'), 'w', encoding='utf-8') as f:
            json.dump({'scenario': 'x', 'variant': 'B', 'd3dCalls': 2}, f)
        warning = 'D3D11 调用记录开着（模式 2）：帧时偏慢，不能和没开的局比'
        check(perf_report.ab_table([run, failed]).startswith(warning), 'A/B warns about mixed modes before the table')
        check(perf_report.ab_table([failed, failed]).startswith(warning), 'A/B warns even when both recorded')


def c_format(path: str, head: str) -> str:
    """The format string of the plugin's Log("<head>...", ...) call in `path` (its adjacent literals joined), as a
    Python % format: the rows the parsers read are made from the plugin's own text, so the two cannot drift apart."""
    import re
    with open(os.path.join(ROOT, path), encoding='utf-8') as f:
        src = f.read()
    j = src.index('Log("' + head) + 4
    parts = []
    while True:
        k = j + 1
        buf = ''
        while src[k] != '"':
            buf += src[k:k + 2] if src[k] == '\\' else src[k]
            k += 2 if src[k] == '\\' else 1
        parts.append(buf)
        rest = src[k + 1:].lstrip()
        if not rest.startswith('"'):
            break
        j = len(src) - len(rest)
    fmt = ''.join(parts).replace('\\"', '"').replace("\\'", "'")
    return re.sub(r'%(?:ll|l)?([udXs])', lambda m: '%' + ('d' if m[1] in 'ud' else m[1]), fmt)


def pacing_note() -> None:
    """The Frames note on a run whose Present waited for the display (sync interval 1), read from the plugin's own
    FRAMERATE lines (src/frame_rate.cpp): at FrameRateCap=0 and at a cap with vsync; none at sync interval 0."""
    off = c_format('src/frame_rate.cpp', 'FRAMERATE FrameRateCap=0')
    sync = c_format('src/frame_rate.cpp', 'FRAMERATE display')
    with tempfile.TemporaryDirectory() as d:
        log = os.path.join(d, 'vehiclecrew.log')
        cases = (([off % 8], {'sync': 1, 'cap': 0, 'hz': None}, 'FrameRateCap=0'),
                 ([sync % (60, 60, 1, 8)], {'sync': 1, 'cap': 60, 'hz': 60}, 'cap 60 at a 60 Hz display'),
                 ([off % 8, sync % (144, 170, 0, 8)], {'sync': 0, 'cap': 170, 'hz': 144}, None),
                 ([], None, None))
        for rows, want, says in cases:
            with open(log, 'w', encoding='utf-8') as f:
                f.writelines(f'[13:00:00.000] {r}\n' for r in rows)
            got = perf_report.read_pacing(log)
            check(got == want, f'read_pacing {rows}: {got}')
            note = perf_report.pacing_note(got)
            check((note is None) == (says is None) and (says is None or (says in note and 'not what a player sees' in note)),
                  f'pacing_note {rows}: {note}')
        with open(log, 'w', encoding='utf-8') as f:
            f.write(f'[13:00:00.000] {off % 8}\n')
        with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as f:
            json.dump({'scenario': 'bench:0', 'warm': 30, 'windows': {'cpu': [0, 10]}, 'd3dCalls': 1}, f)
        report = perf_report.report(d)
        check('Pacing: sync interval 1' in report, 'report.md carries the pacing note under Frames')
        check('D3D11 调用记录开着（模式 1）：帧时偏慢，不能和没开的局比' in report.partition('## Frames')[0],
              'the report warns about D3D11 recording in its header')


def plugin_work_rows() -> None:
    with tempfile.TemporaryDirectory() as folder:
        log = os.path.join(folder, 'vehiclecrew.log')
        start = time.mktime((2026, 11, 7, 13, 0, 0, 0, 0, -1))
        window = (start, start + 20)
        fmt = c_format('src/modules.cpp', 'PERF PLUGIN')
        with open(log, 'w', encoding='utf-8') as file:
            for second, fields in [(1, ('walk', 'game', 99, 100., 1, 1)),
                                   (6, ('walk', 'game', 5, 6., 2, 4)),
                                   (16, ('walk', 'game', 0, 0., 8, 1)),
                                   (16, ('walk', 'workers', 1, 1., 8, 1)),
                                   (16, ('hook', 'DamageObservers', 80, 4., 8, 1)),
                                   (16, ('hook', 'DamageNumbers', 40, 2., 8, 1)),
                                   (16, ('tick', 'JetSoundTick', 1, 2., 8, 1)),
                                   (16, ('vehicle', 'JetSoundTick', 4, 7., 8, 1))]:
                file.write(f'[13:00:{second:02d}.000] {fmt % fields}\n')
        work = perf_report.read_plugin_work(log, window)
        check(work == {('walk', 'game'): (5, 6., 10, 5), ('walk', 'workers'): (1, 1., 8, 1),
                       ('hook', 'DamageObservers'): (80, 4., 8, 1), ('hook', 'DamageNumbers'): (40, 2., 8, 1),
                       ('tick', 'JetSoundTick'): (1, 2., 8, 1), ('vehicle', 'JetSoundTick'): (4, 7., 8, 1)},
              'direct costs retain inactive frames, both entry passes and worker walks')
        with open(os.path.join(folder, 'run.json'), 'w', encoding='utf-8') as file:
            json.dump({'scenario': 'M001', 'warm': 30, 'windows': {'cpu': window}}, file)
        check('| walk | game | 5 | 0.6000 | 1.2000 |' in perf_report.report(folder),
              'perfrun reports weighted time per drawn frame and simulation step')


def probe_parsing() -> None:
    """The measurement probes' rows (src/perf_probe.cpp, crew.cpp PerfTick) and their parsers (cpu-1, hitch-1, hitch-5,
    gpu-2, latency-2, net-1, cpu-11), the rows made from the plugin's own format strings."""
    with tempfile.TemporaryDirectory() as d:
        t0 = time.mktime((2026, 11, 7, 13, 0, 0, 0, 0, -1))
        w = (t0 + 10, t0 + 20)
        log = os.path.join(d, 'vehiclecrew.log')
        perf = c_format('src/crew.cpp', 'PERF %u frames, %u steps')
        frame = c_format('src/perf_probe.cpp', 'PERF FRAME')
        havok = c_format('src/perf_probe.cpp', 'PERF HAVOK %sbuild')
        collide = c_format('src/perf_probe.cpp', 'PERF COLLIDE construct')
        npcmt = c_format('src/npcai.cpp', 'PERF NPCMT')
        graph = c_format('src/perf_probe.cpp', 'PERF COLLIDE GRAPH %u')
        node = c_format('src/perf_probe.cpp', 'PERF COLLIDE NODE')
        contact = c_format('src/perf_probe.cpp', 'PERF COLLIDE CONTACT')
        command = c_format('src/perf_probe.cpp', 'PERF COLLIDE COMMAND')
        listener = c_format('src/perf_probe.cpp', 'PERF COLLIDE LISTENER')
        render = c_format('src/perf_probe.cpp', 'PERF RENDER %u presents')
        net = c_format('src/perf_probe.cpp', 'PERF NET CHANNELS')
        gpu = c_format('src/perf_probe.cpp', 'PERF GPU a frame')
        slow = c_format('src/perf_probe.cpp', 'SLOW FRAME %lld %lld %.1f ms, %u steps: app')
        slow_bare = 'SLOW FRAME %d %d %.1f ms, %d steps'
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[13:00:15.000] ' + perf % (300, 600, 16.7, 60, 30.0, 6, 20, 1, 33, 8.3, 120, 12.0) + '\n')
            f.write('[13:00:20.000] ' + perf % (100, 300, 50.0, 20, 80.0, 100, 20, 40, 33, 16.6, 60, 30.0) + '\n')
            f.write('[13:00:15.000] ' + frame % (300, 10, 0.1, 1.0, 4.0, 0.5, 8.0, 4.0, 0.5, 0.01, 3.0, 5.6) + '\n')
            f.write('[13:00:20.000] ' + frame % (100, 0, 0.1, 1.0, 6.0, 0.7, 40.0, 13.3, 1.5, 0.01, 1.0, 8.6) + '\n')
            f.write('[13:00:15.000] ' + havok % ('', 100, 200.0, 5.0, 100, 100.0, 3.0) + '\n')
            f.write('[13:00:20.000] ' + havok % ('', 200, 600.0, 6.0, 200, 200.0, 4.0) + '\n')
            f.write('[13:00:20.000] ' + havok % ('before ', 100, 100.0, 2.0, 100, 50.0, 1.0) + '\n')
            f.write('[13:00:20.000] ' + havok % ('after ', 100, 500.0, 6.0, 100, 150.0, 4.0) + '\n')
            f.write('[13:00:15.000] ' + collide % (100, 50.0, 60, 60.0, 60, 20, 10.0) + '\n')
            f.write('[13:00:20.000] ' + collide % (150, 80.0, 150, 150.0, 120, 0, 0.0) + '\n')
            f.write('[13:00:40.000] ' + collide % (9, 9.0, 9, 9.0, 9, 9, 9.0) + '\n')
            f.write('[13:00:15.000] ' + npcmt % ('on', 9, 30.0, 0, 0.5, 1.0, 2.0, 4.0, 0.5, 900, 30, 3, 10, 0, 28,
                                             10, 5, 4, 1, 0, 2, 3, 1, 4, 6, 4, 0, 7, 6, 5, 4, 3, 2, 1) + '\n')
            f.write('[13:00:20.000] ' + npcmt % ('on', 9, 40.0, 1, 0.7, 2.0, 2.0, 6.0, 1.5, 1100, 50, 5, 20, 1, 34,
                                             20, 10, 6, 2, 2, 3, 2, 2, 5, 9, 7, 0, 0, 0, 0, 0, 0, 4, 3) + '\n')
            f.write('[13:00:40.000] ' + npcmt % (('off', 1, 0.0, 0, 9.0, 9.0, 9.0, 9.0, 9.0) + (0,) * 25) + '\n')
            f.write('[13:00:20.000] ' + graph % (1, 2, 2, 0, 1, 3.0) + '\n')
            f.write('[13:00:20.000] ' + graph % (2, 1, 2, 0, 0, 1.0) + '\n')
            f.write('[13:00:40.000] ' + graph % (3, 1, 1, 0, 0, 9.0) + '\n')
            f.write('[13:00:20.000] ' + node % (1, 0, 'Grid', 2, 2, 4.0, 2.5, 0.1, 2.9, -1) + '\n')
            f.write('[13:00:20.000] ' + node % (1, 1, 'PostCollide', 1, 0, 0.5, 0.0, 3.0, 3.5, 0) + '\n')
            f.write('[13:00:20.000] ' + node % (2, 0, 'Grid', 1, 1, 2.0, 1.0, 0.0, 2.0, -1) + '\n')
            f.write('[13:00:40.000] ' + node % (3, 0, 'Grid', 1, 1, 9.0, 9.0, 0.0, 9.0, -1) + '\n')
            f.write('[13:00:15.000] ' + contact % (1, 1, 4.0, 0.2, 0) + '\n')
            f.write('[13:00:20.000] ' + contact % (2, 1, 5.0, 0.3, 3) + '\n')
            f.write('[13:00:40.000] ' + contact % (3, 1, 20.0, 1.0, 1) + '\n')
            f.write('[13:00:20.000] ' + command % (1, 2, 30) + '\n')
            f.write('[13:00:20.000] ' + command % (2, 2, 35) + '\n')
            f.write('[13:00:20.000] ' + listener % (1, 4, 0x6DACC8, 10, 2.0) + '\n')
            f.write('[13:00:20.000] ' + listener % (2, 4, 0x6DACC8, 12, 3.0) + '\n')
            f.write('[13:00:40.000] ' + listener % (3, 4, 0x6DACC8, 40, 19.0) + '\n')
            f.write('[13:00:20.000] ' + render % (400, 0.2, 3.0, 12.5, 40.0, 20.0, 45.0, 90.0, 2,
                                                  1200, 300, 0, 0, 0, 7, 2500) + '\n')
            f.write('[13:00:15.000] ' + gpu % (40.0, 12.0, 0.0, 0.25, 0.0, 1.5, 300.0, 0.8) + '\n')
            f.write('[13:00:20.000] ' + gpu % (60.0, 8.0, 1.0, 0.35, 0.1, 2.5, 500.0, 1.2) + '\n')
            f.write('[13:00:20.000] ' + net % ('bit 0x4 10/500 B, bit 0x10 5/100 B', 'head 0x00000F01 3/90 B',
                                               20, 4.0, 0.2) + '\n')
            f.write('[13:00:16.000] ' + slow % (1000, 2000, 40.0, 3, 1.0, 5.0, 30.0, 2.0, 2.0) + '\n')
            f.write('[13:00:18.000] ' + slow_bare % (5000, 5500, 35.0, 2) + '\n')
            f.write('[13:00:40.000] ' + perf % (300, 300, 16.7, 60, 99.0, 9, 20, 9, 33, 16.7, 60, 99.0) + '\n')
        rows = perf_report.read_perf(log, w)
        check([(r[1], r[6]) for r in rows] == [(300, 600), (100, 300)], 'PERF frames and steps from the frame anchor')
        s = perf_report.frame_summary(rows)
        check(s['steps'] == 900 and abs(s['steps_per_frame'] - 2.25) < 1e-9 and s['unit'] == 'frame',
              'the frame summary counts frames, the steps a frame apart (cpu-1)')
        sp = perf_report.read_frame_split(log, w)
        check(sp['frames'] == 400 and sp['no step'] == 10 and abs(sp['draw'] - (300 * 4 + 100 * 6) / 400) < 1e-9,
              'PERF FRAME: each part weighted by the frames split')
        check(abs(sp['a step'] - (300 * 8 + 100 * 40) / (300 * 8 / 4 + 100 * 40 / 13.3)) < 1e-6,
              "a step: the steps' time over their count, not a mean of the rows' means")
        check(abs(sp['without steps'] - (300 * 5.6 + 100 * 8.6) / 400) < 1e-9, 'the n = 0 floor (cpu-11) read')
        h = perf_report.read_havok(log, w)
        check(h['build'] == (300, 800.0 / 300, 6.0) and h['finish'] == (300, 1.0, 4.0),
              'Havok timings weight each graph by its call count')
        check(h['before objects build'] == (100, 1.0, 2.0) and h['after objects build'] == (100, 5.0, 6.0)
              and h['before objects finish'] == (100, 0.5, 1.0) and h['after objects finish'] == (100, 1.5, 4.0),
              'Havok reports the two steps separately without double counting the legacy totals')
        mt = perf_report.read_npc_parallel(log, w)
        check(mt.get('rows') == 2 and mt['mode'] == 'on' and mt['threads'] == 9 and abs(mt['decided'] - 35.0) < 1e-9 and
              abs(mt['gather'] - 0.6) < 1e-9 and abs(mt['decide'] - 1.5) < 1e-9 and abs(mt['stock think'] - 2.0) < 1e-9 and
              abs(mt['apply'] - 5.0) < 1e-9 and abs(mt['asks at apply'] - 1.0) < 1e-9 and mt['faults'] == 1 and
              mt['kept'] == 2000 and mt['asked at apply'] == 80 and mt['no intent'] == 8 and mt['stale'] == 30 and
              mt['differs'] == 1 and mt['shadowed'] == 62 and
              mt['by ask'] == {'pick': 30, 'hold': 15, 'close': 10, 'ray': 3, 'clear': 2, 'floor': 6} and
              mt['by cause'] == {'no answer': 5, 'other object': 5, 'weapon': 3, 'held': 9, 'drift': 15, 'plan': 11,
                                 'line': 0} and
              mt['unused'] == {'pick': 7, 'hold': 6, 'close': 5, 'ray': 4, 'clear': 3, 'floor': 4}, "PERF NPCMT: the soldiers' Think split, its counters summed in the clean window")
        c = perf_report.read_collide(log, w)
        check(c == {'construct': (250, 130.0), 'dispatch': (210, 210.0), 'sleep': (20, 10.0), 'mode0': 180},
              'collision timing keeps empty graphs, non-mode-0 dispatches and waits distinct')
        trace = perf_report.read_collide_tasks(log, w)
        check(trace['graphs'] == 2 and trace['complete'] == 1 and trace['wait_ms'] == 4.0
              and trace['chains'] == {('Grid', 'PostCollide'): 1} and trace['tasks']['Grid'] == [3, 3, 6., 3.5],
              'collision task report weights callback spans and excludes partial graphs from tail chains')
        events = perf_report.read_post_collide(log, w)
        check(events['graphs'] == 2 and events['dispatch_ms'] == 9.0 and events['signal_ms'] == 0.5
              and events['dropped'] == 3 and events['commands'] == {2: 65}
              and events['listeners'] == {(4, 0x6DACC8): [22, 5.0]},
              'PostCollide joins command and listener rows only to sampled graphs in the window')
        r = perf_report.read_render(log, w)
        check(r['presents'] == 400 and r['stepped_worst'] == 90.0 and r['unpaired'] == 2 and r['submits'][0] == 1200
              and r['meshes'] == 2500, 'PERF RENDER: presents, input to present, submits by pass (gpu-2, latency-2)')
        g = perf_report.read_gpu(log, w)
        check(g['rows'] == 2 and abs(g['queries'] - 50.0) < 1e-9 and abs(g['pending'] - 10.0) < 1e-9
              and g['query_worst'] == 2.5 and abs(g['palettes'] - 400.0) < 1e-9 and abs(g['palette_ms'] - 1.0) < 1e-9,
              'PERF GPU: occlusion query reads and skin palettes a frame (gpu-5, gpu-6)')
        n = perf_report.read_net(log, w, 10.0)
        check(n['channels'][('out', 'bit 0x4')] == (1.0, 50.0) and n['channels'][('in', 'head 0x00000F01')] == (0.3, 9.0)
              and n['walks'] == 20, 'PERF NET CHANNELS: messages and bytes a second by channel, world walks (net-1)')
        sl = perf_report.read_slow(log)
        check(sl == [(1000, 2000, 40.0, 3, (1.0, 5.0, 30.0, 2.0, 2.0)), (5000, 5500, 35.0, 2, None)],
              'SLOW FRAME rows with and without the split (hitch-1)')
        st = os.path.join(d, 'stacks.txt')
        with open(st, 'w', encoding='utf-8') as f:
            f.write('D EDF.dll 1 2\nQ 10000000\nT 7 1 @1500 EDF.dll+10 EDF.dll+20\nT 7 1 @3000 EDF.dll+30\n'
                    'T 7 1 @5200 EDF.dll+40\nT 8 1 EDF.dll+50\n')
        ts = perf_report.read_timed_samples(st)
        check(ts['7'][0] == (1500, ['EDF.dll+10', 'EDF.dll+20']) and ts['8'] == [(None, ['EDF.dll+50'])],
              "rip_sampler's T lines with their QPC, and an older sampler's without")
        check(perf_report.in_slow(ts['7'], sl) == [['EDF.dll+10', 'EDF.dll+20'], ['EDF.dll+40']],
              'the stacks inside a slow frame by QPC')
        coop = os.path.join(d, 'coop.log')
        with open(coop, 'w', encoding='utf-8') as f:
            f.write('[2026-11-07 13:00:15.000] STATS last 5s: game sends 40 kbps avg, busiest second 80 kbps, to 2 '
                    'players, 90 B/packet avg (largest 900), 0% copies | wire up 50 kbps down 30 kbps, relayed 0\n')
        check(perf_report.read_coop(coop, w) == [(40.0, 80.0, 2, 50.0, 30.0)], "EDF6Coop's STATS rows (its dated stamp)")
        loads = os.path.join(d, 'loads.log')
        with open(loads, 'w', encoding='utf-8') as f:
            # src/mission_watch.cpp: each row names the phase starting and the one that ended with its ms
            phase = c_format('src/mission_watch.cpp', 'MISSION phase %s (%s')
            done = c_format('src/mission_watch.cpp', 'MISSION phases done')
            mem = c_format('src/bigworld.cpp', 'MEMORY %s')
            for h, ms in ((13, 3000), (14, 900)):
                f.write(f'[{h}:00:00.000] ' + phase % ("the game's player preload", 'since none', 0) + '\n'
                        f'[{h}:00:01.000] ' + phase % ('models', "the game's player preload", ms) + '\n'
                        f'[{h}:00:05.000] ' + done % ('models', 4000) + '\n'
                        f'[{h}:00:07.500] ' + mem % ('the map in', 5000, 6000, 4000, 9000, 32000, 20000, 40000) + '\n')
        ls = perf_report.read_loads(loads)
        check(len(ls) == 2 and ls[0]['preload_s'] == 5.0 and ls[0]['map_s'] == 2.5 and
              ls[0]['memory']['the map in'] == (5000, 6000, 4000) and
              ("the game's player preload", 900) in ls[1]['phases'],
              'MISSION phases and MEMORY points by entry (hitch-5)')
        txt = '\n'.join(perf_report.loads_text(ls))
        check('| 1 | cold (the launch first) |' in txt and '| 2 | warm (again) |' in txt, 'the first entry cold, the next warm')
        pm = os.path.join(d, 'presentmon.csv')
        with open(pm, 'w', encoding='utf-8') as f:
            f.write('Application,PresentMode,Dropped,MsBetweenDisplayChange,MsUntilDisplayed\n'
                    'EDF6.exe,Hardware: Independent Flip,0,16.6,20\nEDF6.exe,Hardware: Independent Flip,1,0,0\n'
                    'EDF6.exe,Hardware: Independent Flip,0,33.4,30\n')
        p = perf_report.presentmon_summary(pm)
        check(p['presents'] == 3 and p['dropped'] == 1 and abs(p['change_mean'] - 25.0) < 1e-9 and
              p['modes'] == {'Hardware: Independent Flip': 3}, 'PresentMon: display changes, not displayed (latency-2)')
        check(p['until_count'] == 2 and p['until_p95'] == 30 and p['until_p99'] == 30 and
              p['issued_p95'] is None, 'PresentMon only counts valid display observations')
        img = perf_report.Image.__new__(perf_report.Image)
        img.names = {}
        img.pdata = sorted([(0x111B8E0, 0x111B9E0), (perf_report.APP_FRAME, perf_report.APP_FRAME + 0x400),
                            (perf_report.SYSTEM_UPDATE, perf_report.SYSTEM_UPDATE + 0x1000), (0x118DFF0, 0x118E100),
                            (0x65F10, 0x66000)])
        img.starts = [b for b, _ in img.pdata]
        img.slot_class = {}
        check(perf_report.thread_role(img, [['ntdll.dll+1', 'EDF.dll+111b900', 'EDF.dll+3e700']] * 5) == 'render thread',
              'the render thread told by its entry, not by the xgs thread start every xgs thread has')
        check(perf_report.thread_role(img, [['ntdll.dll+1', 'EDF.dll+11a2eca', 'EDF.dll+3e700']] * 5) ==
              'game thread (main loop)', 'the game thread at full speed: in the main loop, not System::update')

        class Named:
            def func(self, f: str, leaf: bool) -> tuple[str, str]:
                return f, {'EDF6VehicleCrew.dll+10': 'crew::perfprobe::FenceHook'}.get(f, 'crew::Other')
        pf = perf_report.plugin_functions(Named(), [['ntdll.dll+1', 'EDF.dll+50e00', 'EDF6VehicleCrew.dll+10',
                                                     'EDF.dll+11a305f']] * 3, 10, 16.7)
        check(pf == ['no plugin frames'], 'the measurement probes are not the plugin\'s cost (they call through)')

        class Hooks:
            def func(self, f: str, leaf: bool) -> tuple[str, str]:
                return f, {'EDF6VehicleCrew.dll+20': 'crew::ThinkHook<0>', 'EDF6VehicleCrew.dll+30': 'crew::Think',
                           'EDF6VehicleCrew.dll+10': 'crew::perfprobe::UpdateHook'}.get(f, 'crew::Other')
        stock = ['EDF.dll+596b60', 'EDF6VehicleCrew.dll+20', 'EDF6VehicleCrew.dll+10', 'EDF.dll+1198000']
        own = ['ntdll.dll+1', 'EDF6VehicleCrew.dll+30', 'EDF6VehicleCrew.dll+20', 'EDF6VehicleCrew.dll+10']
        called = ['EDF.dll+7000', 'EDF6VehicleCrew.dll+30', 'EDF6VehicleCrew.dll+20', 'EDF.dll+1198000']
        check(not perf_report.plugin_owns(Hooks(), stock), "the stock Think under ThinkHook is the game's own work")
        check(perf_report.plugin_owns(Hooks(), own) and perf_report.plugin_owns(Hooks(), called),
              "the plugin's code, and the game code it calls, are its own work")
        pf = perf_report.plugin_functions(Hooks(), [stock, own, called, called], 10, 20.0)
        check(pf[0].endswith('100.0%, 20.00 ms/frame') and pf[1].endswith('75.0%, 15.00 ms/frame'),
              'both shares reported: on the stack, and its own work')
        def ph(*frames: str) -> str:
            return perf_report.phase_of(img, list(frames))[0]
        check(ph('EDF.dll+118e000', 'EDF.dll+1198fa0') == 'draw: camera / Umbra 0x118DFF0', 'the draw split by its part')
        check(ph('EDF.dll+65f20', 'EDF.dll+1199100') == 'ai_update (waiting on the xgs pool 0x65F10)',
              "a phase's wait on the xgs pool apart")
        class Join:
            def func(self, f: str, leaf: bool) -> tuple[str, str]:
                return f, {'EDF6VehicleCrew.dll+40': 'crew::HookJoin'}.get(f, 'crew::Other')
        hooked = ['ntdll.dll+1', 'EDF6VehicleCrew.dll+50', 'EDF6VehicleCrew.dll+40', 'EDF.dll+1199400']
        check(perf_report.phase_of(img, hooked, Join())[0] == 'object_update (waiting on the xgs pool 0x65F10)',
              "the plugin's join that replaces 0x65F10 (ScenePool) is the same wait on the pool")
        check(perf_report.phase_of(img, hooked)[0] == 'object_update' and
              perf_report.phase_of(img, ['ntdll.dll+1', 'EDF6VehicleCrew.dll+50', 'EDF.dll+1199400'],
                                   Join())[0] == 'object_update', 'other plugin frames, or no names, are not the wait')
        check(ph('ntdll.dll+1', 'EDF.dll+705627') == 'app: network / Steam / EOS', 'Application::Update by call')
        check(ph('ntdll.dll+1', 'EDF.dll+11a305f') == 'main loop: render fence wait 0x111CC20', 'the main loop by part')
        check(ph('ntdll.dll+1') == 'outside the frame loop', 'nothing of the frame: outside it')
        class Cave:
            def func(self, f: str, leaf: bool) -> tuple[str, str]:
                return f, {'EDF6VehicleCrew.dll+40': 'crew::UpdateObject'}.get(f, 'crew::Other')
        caved = ['EDF.dll+575bd0', 'EDF6VehicleCrew.dll+40', '?+7ffd1cd8000e']
        check(perf_report.phase_of(img, caved, Cave())[0] == 'object_update',
              "a walk ended at target_grid's slot-5 cave: object_update, not outside the frame loop")
        check(not perf_report.plugin_owns(Cave(), caved)
              and perf_report.plugin_owns(Cave(), caved[1:])
              and perf_report.plugin_owns(Cave(), ['EDF6VehicleCrew.dll+30'] + caved),
              'the grid wrapper owns its own bookkeeping and nested plugin work, not the native virtual')
        img.pdata.append((0x575bd0, 0x575c00))
        img.pdata.sort()
        img.starts = [b for b, _ in img.pdata]
        img.slot_class[0x575bd0] = 'Soldier#5'
        lines = perf_report.phases(img, [caved], 10, Cave())
        check(any(line.endswith('Soldier#5') for line in lines), 'the class under the slot-5 wrapper remains visible')
        check(perf_report.phase_of(img, caved)[0] == 'outside the frame loop' and
              perf_report.phase_of(img, ['EDF6VehicleCrew.dll+30', '?+7ffd1cd8000e'], Cave())[0] == 'outside the frame loop',
              'without the plugin names, or under another plugin function: still outside')

        with tempfile.TemporaryDirectory() as r:
            epoch = time.mktime((2026, 11, 7, 13, 0, 0, 0, 0, -1))
            with open(os.path.join(r, 'stacks.txt'), 'w', encoding='utf-8') as f:
                f.write('T 1 10 EDF.dll+575bd0 EDF.dll+1199400\n' * 24)
            with open(os.path.join(r, 'vehiclecrew.log'), 'w', encoding='utf-8') as f:
                f.write('[13:00:06.000] ' + perf % (500, 300, 10., 100, 16., 0, 20, 0, 33, 16.7, 60, 17.) + '\n')
                f.write('[13:00:17.000] ' + perf % (100, 200, 50., 20, 65., 90, 20, 80, 33, 25., 40, 30.) + '\n')
            for start, end in [(11, 18), (19, 21)]:
                windows = dict(cpu=[epoch, epoch+10], stacks=[epoch+start, epoch+end])
                with open(os.path.join(r, 'run.json'), 'w', encoding='utf-8') as f:
                    json.dump(dict(scenario='range:8', warm=0, windows=windows), f)
                text = perf_report.report(r, img=img)
                with open(os.path.join(r, 'metrics.json'), encoding='utf-8') as f:
                    phases = json.load(f)['phases']
                if start == 11:
                    check(phases.get('object_update ms/step') == 25. and '50.00 ms/frame' in text,
                          'stack attribution follows the wave when sampled, not the earlier clean window')
                else:
                    check(not phases and 'Only sample shares' in text, 'a short stack window cannot borrow earlier times')


def census_scaling() -> None:
    """The object census (src/perf_census.cpp) and PERF VISIBLE (perf_probe.cpp) rows, made from the plugin's own
    format strings: each kind weighted by its period's samples, the rows after a head outside the window not counted;
    report() writes them into report.md and metrics.json; the scaling table's rows, slopes and log-log exponents, a leg
    that did not hold its population marked and left out of the fits; summary.md flags it."""
    with tempfile.TemporaryDirectory() as d:
        t0 = time.mktime((2026, 11, 7, 13, 0, 0, 0, 0, -1))
        w = (t0 + 10, t0 + 20)
        head = c_format('src/perf_census.cpp', 'PERF CENSUS %u samples')
        team = c_format('src/perf_census.cpp', 'PERF CENSUS TEAM')
        scene = c_format('src/perf_census.cpp', 'PERF CENSUS SCENE')
        visible = c_format('src/perf_probe.cpp', 'PERF VISIBLE')
        objects = c_format('src/crew.cpp', 'PERF OBJECTS')
        perf = c_format('src/crew.cpp', 'PERF %u frames, %u steps')
        run = os.path.join(d, 'run')
        os.makedirs(run)
        log = os.path.join(run, 'vehiclecrew.log')
        with open(log, 'w', encoding='utf-8') as f:
            for stamp, rows in (
                    ('13:00:15', [head % (10, 1, 0.2, 0.5, 130.0, 2, 300.0, 1),
                                  team % (1, 'GIANTANT01', 100.0, 120), team % (0, 'Player', 1.0, 1),
                                  scene % ('xgs::Thing<a, b>', 300.0, 310)]),
                    ('13:00:20', [head % (30, 0, 0.4, 0.9, 241.0, 3, 500.0, 1),
                                  team % (1, 'GIANTANT01', 200.0, 210), team % (1, 'GIANTSPIDER01', 40.0, 41),
                                  team % (0, 'Player', 1.0, 1), scene % ('xgs::Thing<a, b>', 500.0, 520),
                                  visible % (3.0, 900.0, 600.0, 200.0, 100.0, 400.0)]),
                    ('13:00:16', [visible % (5.0, 1100.0, 800.0, 200.0, 100.0, 600.0)]),
                    ('13:00:40', [head % (99, 0, 9.0, 9.0, 9.0, 1, 9.0, 1), team % (1, 'GIANTANT01', 9999.0, 9999),
                                  scene % ('xgs::Thing<a, b>', 9999.0, 9999),
                                  visible % (9.0, 9.0, 9.0, 9.0, 9.0, 9.0)])):
                for row in rows:
                    f.write(f'[{stamp}.000] {row}\n')
            f.write('[13:00:15.000] ' + perf % (300, 600, 20.0, 50, 30.0, 6, 20, 1, 33, 8.3, 120, 12.0) + '\n')
            f.write('[13:00:15.000] ' + objects % (1000, 1, 120) + '\n')
        c = perf_report.read_census(log, w)
        ant = c['teams'][1]['GIANTANT01']
        check(c['samples'] == 40 and c['skipped'] == 1 and abs(ant[0] - 175.0) < 1e-9 and ant[1] == 210
              and abs(c['teams'][1]['GIANTSPIDER01'][0] - 30.0) < 1e-9 and c['teams'][0]['Player'] == (1.0, 1)
              and abs(c['sample_ms'] - 0.35) < 1e-9 and c['sample_worst'] == 0.9
              and abs(c['scene']['xgs::Thing<a, b>'][0] - 450.0) < 1e-9 and c['scene']['xgs::Thing<a, b>'][1] == 520,
              'PERF CENSUS: each kind weighted by its period\'s samples (absent: 0), the max the max, a class name '
              'with spaces read whole, the rows of a period outside the window left out')
        check(list(c['teams'][1]) == ['GIANTANT01', 'GIANTSPIDER01'], 'the census kinds most numerous first')
        v = perf_report.read_visible(log, w)
        check(v['rows'] == 2 and v['visible'] == 1000.0 and v['view0'] == 700.0 and v['skinned'] == 500.0
              and v['collects'] == 4.0, 'PERF VISIBLE: Umbra found objects by view and skinned instances a frame')
        with open(os.path.join(run, 'run.json'), 'w', encoding='utf-8') as f:
            json.dump({'scenario': 'bench:1000', 'warm': 30, 'windows': {'cpu': [t0 + 10, t0 + 20]},
                       'population': {'want': 1000, 'mean': 1000.0, 'max': 1000, 'held': True}}, f)
        text = perf_report.report(run)
        with open(os.path.join(run, 'metrics.json'), encoding='utf-8') as f:
            m = json.load(f)
        check('## Object census' in text and '| 1 enemies | GIANTANT01 | 175.0 | 210 |' in text
              and 'skinned instances a frame 500' in text, 'report.md: the census and the Umbra / skinned line')
        check(m['objects']['enemies'] == [1000.0, 1000] and m['census']['teams']['1']['GIANTANT01'] == [175.0, 210]
              and m['visible']['visible'] == 1000.0 and m['frames']['mean_ms'] == 20.0 and m['population']['held'],
              'metrics.json: the report\'s numbers as data')

        def leg(name: str, enemies: float, frame: float, ai: float, held: bool | None = True) -> str:
            x = os.path.join(d, name)
            os.makedirs(x)
            pop = None if held is None else {'want': 4000, 'held': held}
            with open(os.path.join(x, 'metrics.json'), 'w', encoding='utf-8') as f:
                json.dump({'objects': {'enemies': [enemies, enemies]}, 'frames': {'mean_ms': frame},
                           'phases': {'ai_update ms/step': ai}, 'population': pop}, f)
            return x
        dirs = [leg('bench_2000', 2000, 16.0, 8.0), leg('bench_500', 500, 10.0, 2.0), leg('bench_1000', 1000, 12.0, 4.0),
                leg('bench_4000', 3000, 90.0, 90.0, False), os.path.join(d, 'missing')]
        table = perf_report.scaling_table(dirs).splitlines()

        def cells(row: str) -> list[str]:
            return [c.strip() for c in row.strip().strip('|').split('|')]
        cols = cells(table[2])
        fi, ai = cols.index('frame ms'), cols.index('ai_update ms/step')
        rows = [cells(r) for r in table[4:]]
        check([r[0] for r in rows[:4]] == ['bench_500', 'bench_1000', 'bench_2000', 'bench_4000'],
              'the scaling table: a row a leg by its enemies, a leg without metrics.json left out')
        check(rows[3][2] == '**no** (want 4000)' and rows[0][2] == 'yes', 'a leg that did not hold E is marked')
        check(rows[4][0] == 'slope per 1000' and rows[4][fi] == '+4.00' and rows[4][ai] == '+4.00'
              and rows[5][ai] == '1.00' and float(rows[5][fi]) < 1.0,
              'the slope per 1000 enemies and the log-log exponent, the un-held leg not fitted')
        check(perf_report.scaling_table([dirs[1]]).count('slope per 1000 |') == 0, 'one leg: no slope')
        x = os.path.join(d, 'short')
        os.makedirs(x)
        with open(os.path.join(x, 'run.json'), 'w', encoding='utf-8') as f:
            json.dump({'scenario': 'bench:4000', 'population': {'want': 4000, 'mean': 2500.0, 'max': 2600,
                                                                 'held': False}}, f)
        check('population not held: 2500 of 4000 (max 2600)' in perfrun.legs_table([x]),
              'summary.md: a bench leg that fell short says so')


def vanilla_names() -> None:
    """Stack frames named from the vanilla indexes: edf6-vanilla-re's reviewed names over the code index's labels, only
    for the EDF.dll build they were made from; a source missing (CI) or of another build gives no names, no error."""
    sha = 'ab' * 32
    with tempfile.TemporaryDirectory() as d:
        code, re_ = os.path.join(d, 'code'), os.path.join(d, 're')
        os.makedirs(os.path.join(code, 'function-index'))
        os.makedirs(os.path.join(re_, 'shared', 'functions'))
        with open(os.path.join(code, 'function-index', 'summary.json'), 'w', encoding='utf-8') as f:
            json.dump({'images_sha256': {'EDF.dll': sha.upper()}}, f)
        with open(os.path.join(code, 'function-index', 'functions.tsv'), 'w', encoding='utf-8', newline='') as f:
            f.write('module\trva\tlabel\tlabel_kind\n'
                    'EDF.dll\t0x6A8B50\tFUN_1806a8b50_guess\tghidra\n'
                    'EDF.dll\t0x111B8E0\tTalkScript::Run\tsymbol\n'
                    'EDF.dll\t0x200000\tLAB_180200000\taddress_label\n'
                    'EDF6.exe\t0x1000\tWinMain\tsymbol\n')
        with open(os.path.join(re_, 'shared', 'builds.tsv'), 'w', encoding='utf-8', newline='') as f:
            f.write(f'build\tmodule\tsha256\nsteam\tEDF.dll\t{sha}\nother\tEDF.dll\t{"cd" * 32}\n')
        with open(os.path.join(re_, 'shared', 'functions', 'EDF.dll.tsv'), 'w', encoding='utf-8', newline='') as f:
            f.write('build\trva\tname\nsteam\t0x006A8B50\tWeapon_RadioContact::UpdateCall\n'
                    'other\t0x00300000\tNotThisBuild\n')
        with open(os.path.join(code, 'function-index', 'unwind-ranges.tsv'), 'w', encoding='utf-8') as f:
            f.write('module\tbegin_rva\tend_rva\tclassification\towner_rva\n'
                    'EDF.dll\t0x4000\t0x4030\texact_entry\t0x4000\n'
                    'EDF.dll\t0x4030\t0x40b0\towned_range\t0x4000\n'
                    'EDF.dll\t0x40b0\t0x40c1\towned_range\t0x4000\n'
                    'EDF.dll\t0x4100\t0x4200\towned_range\t0x8000\n'
                    'EDF6.exe\t0x4300\t0x4400\towned_range\t0x4000\n')
        split = perf_report.Image.__new__(perf_report.Image)
        split.pdata = [(0x4000,0x4030),(0x4030,0x40b0),(0x40b0,0x40c0),(0x4100,0x4200),(0x4300,0x4400)]
        split.starts = [b for b, _ in split.pdata]
        split.owners = perf_report.vanilla_owners(sha, code, split.pdata)
        check(split.owners == {0x4030: 0x4000} and split.start(0x40af) == 0x4000 and
              split.start(0x40b0) == 0x40b0 and split.start(0x40c0) is None,
              'native unwind ownership only for verified ranges and known function entries')
        check(not perf_report.vanilla_owners('cd' * 32, code, split.pdata), 'ignore foreign image ranges')
        names = perf_report.vanilla_names(sha, code, re_)
        check(names == {0x6A8B50: 'Weapon_RadioContact::UpdateCall', 0x111B8E0: 'TalkScript::Run'},
              f'vanilla names: reviewed over index, this build, no address labels or other modules ({names})')
        check(perf_report.vanilla_names('ef' * 32, code, re_) == {}, 'vanilla names: another build gives none')
        check(perf_report.vanilla_names(sha, os.path.join(d, 'none'), os.path.join(d, 'none')) == {},
              'vanilla names: missing sources give none')
        img = perf_report.Image.__new__(perf_report.Image)
        img.pdata, img.starts, img.slot_class, img.names = [(0x6A8B50, 0x6A8C00)], [0x6A8B50], {}, names
        check(img.name(0x6A8B50) == '0x6a8b50 Weapon_RadioContact::UpdateCall', f'named frame ({img.name(0x6A8B50)})')


def perfrun_probe_options() -> None:
    _, o = perfrun.options(['M001', '--dll', 'installed', '--cycle', '3', '--cycle-stay', '10'])
    check(o['cycle'] == 3 and o['cycle_stay'] == 10.0, '--cycle N and --cycle-stay S')
    _, o = perfrun.options(['M001', '--dll', 'installed', '--key', '4d@50', '--key', 'esc@60:500'])
    check(o['keys'] == [('4d', 50.0, 300), ('esc', 60.0, 500)], '--key SPEC@S[:MS], 300 ms by default')
    for bad in (['M001', '--dll', 'installed', '--presentmon', os.path.join(ROOT, 'no-such-presentmon.exe')],
                ['M001', '--dll', 'installed', '--cycle', '2', '--ab', __file__, __file__]):
        try:
            perfrun.options(bad)
            check(False, f'{bad[3]} refused')
        except SystemExit:
            pass
    a = perfrun.presentmon_args('pm.exe', 42, 20, 'o.csv')
    check(a[:3] == ['pm.exe', '--process_id', '42'] and '--v1_metrics' in a and '--terminate_after_timed' in a,
          'PresentMon: the game only, timed to the clean window, v1 columns')
    src = inspect.getsource(perfrun.one_run)
    check('cycle=(cycle, stay, False) if cycle else None' in src and 'during=None if cycle' in src,
          'a load run hands drive.run the cycle and samples nothing')
    check("coop.log" in src and 'run_log(clog, clog_at)' in src, "this launch's part of EDF6Coop.log kept as coop.log")
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, 'run.json'), 'w') as f:
            json.dump({'scenario': 'M001', 'cycle': 2}, f)
        with open(os.path.join(d, 'vehiclecrew.log'), 'w') as f:
            f.write("[13:00:00.000] MISSION phase the game's player preload (in 0 ms)\n"
                    '[13:00:05.000] MISSION phases done (all 4000 ms)\n')
        t = perfrun.loads_report(d)
        check('left and entered again 2 times' in t and '| 1 | cold' in t and
              os.path.exists(os.path.join(d, 'loads.md')), "a load run's loads.md")


def drive_during() -> None:
    import drive
    from unittest.mock import Mock, patch
    for launched, running, sent in ((42, [42], True), (42, [42, 43], False), (42, [43], False), (None, [42], False)):
        gate, busy = drive.Gate(), Mock()
        gate.started = Mock(pid=launched) if launched else None
        if launched:
            gate.started.alive.return_value = True
        with patch.object(drive, 'game_pids', return_value=running), patch.object(drive, 'command') as command:
            perfrun.watch_busy(busy, 'scratch', gate)
            pid, low_memory = busy.start.call_args.args
            check(pid() == launched, 'monitor only the game this run started')
            low_memory()
            check(gate.quit_sent == sent, 'low memory quit must still own the only game')
            if sent:
                command.assert_called_once_with('scratch', 'quit')
                gate.started.alive.return_value = False
                check(pid() is None, 'no monitoring after this handle signalled')
            else:
                command.assert_not_called()
    src = inspect.getsource(drive._session)   # drive.run's launch and stay
    check('during' in inspect.signature(drive.run).parameters and 'not worker.is_alive()' in src,
          "drive.run's stay ends when `during` returns")


def one_run_mission_ready() -> None:
    import drive
    from unittest.mock import patch
    with tempfile.TemporaryDirectory(prefix=f'perfrun-{os.getpid()}-') as d:
        game = os.path.join(d, 'game')
        os.makedirs(drive.plugins(game))
        _, opts = perfrun.options(['M001', '--dll', 'installed'])
        check(opts['calls'] == 0, 'performance measurements default to no recording')
        _, opts = perfrun.options(['M001', '--dll', 'installed', '--calls', '2'])
        events = []
        launches = []

        def launch(*args, **kwargs):
            launches.append((kwargs['calls'], kwargs['calls_out']))
            check(kwargs['extra'] == ('running',), 'one_run requests the actual mission entry')
            kwargs['during']()
            return 0

        def ready(*args):
            events.append('mission running')

        def sampled(out, warm, cpu, stacks, interval, marks, pm, **_):
            events.append('warm-up')
            marks['windows'] = {'cpu': [1, 2]}

        with patch.object(drive, 'game_pids', return_value=[]), patch.object(drive, 'run', launch), \
             patch.object(perfrun, 'wait_next', side_effect=ready) as wait, patch.object(perfrun, 'sample', sampled):
            rc = perfrun.one_run(game, 'M001', os.path.join(d, 'out'), None, opts)
            check(rc == 0 and events == ['mission running', 'warm-up'], 'one_run warm-up follows mission entry')
            check(launches == [(2, os.path.join(d, 'out', 'd3d-calls'))], '--calls 2 reaches drive.run with a local folder')
            with open(os.path.join(d, 'out', 'run.json'), encoding='utf-8') as f:
                check(json.load(f)['d3dCalls'] == 2, 'run.json records --calls 2')
            wait.side_effect = None
            wait.return_value = 'the mission failed to enter'
            opts['ini'] = ['d3DCALLS=0']
            rc = perfrun.one_run(game, 'M001', os.path.join(d, 'failed'), None, opts)
            with open(os.path.join(d, 'failed', 'run.json'), encoding='utf-8') as f:
                record = json.load(f)
            check(rc != 0 and 'windows' not in record and record['error'] == wait.return_value,
                  'one_run records a failed entry without a sample')
            check(record['d3dCalls'] == 0, '--ini overrides --calls in run.json even on a failed entry')


def ini_option() -> None:
    try:
        perfrun.options(['stress:1', '--dll', 'installed', '--flip', 'D3DCalls=2'])
    except SystemExit as exc:
        check('cannot --flip: d3dcalls' in str(exc), 'recording is fixed at launch')
    else:
        check(False, '--flip D3DCalls must be refused')
    _, o = perfrun.options(['stress:1', '--ini', 'HavokMultithread=1', '--ini', 'Debug=0', '--dll', 'installed'])
    check(o['ini'] == ['HavokMultithread=1', 'Debug=0'], '--ini repeats, in order')
    check(perfrun.launch_settings(o) == (('Debug=1', 'PerfProbe=1', 'HavokMultithread=1', 'Debug=0'), 0) and
          'ini=settings,' in inspect.getsource(perfrun.one_run), '--ini reaches drive.run after Debug=1 and PerfProbe=1')
    # What is read once in a launch cannot be flipped in it: by the ini's own words.
    import config_keys
    once = {k.name for k in config_keys.KEYS if isinstance(k, config_keys.Key) and re.search('启动时读取|改后要重启游戏', ''.join(k.ini or ()))}
    check(once and once <= perfrun.FIXED, f'fixed in a launch: {sorted(once - perfrun.FIXED)}')
    names = {k.name for k in config_keys.KEYS if isinstance(k, config_keys.Key)}
    check(perfrun.FIXED <= names, f'FIXED names a key that is gone: {sorted(perfrun.FIXED - names)}')
    _, formation = perfrun.options(['range:8', '--dll', 'installed', '--flip', 'AirframeCoarseShape=1'])
    check(len(formation['legs']) >= 2 and not any(leg['stay'] for leg in formation['legs']),
          'an already constructed body keeps its original collision shape until the next mission')
    for name in ('PerfProbe', 'TexturePool', 'PerfPreferCores', 'StepAb', 'SceneWorkers',
                 'PictureSplit', 'SnapshotProbe'):
        try:
            perfrun.options(['stress:1', '--dll', 'installed', '--flip', name + '=1'])
            check(False, f'--flip {name} must be refused')
        except SystemExit as exc:
            check('separate launch' in str(exc), f'--flip {name}: a launch each')
    try:
        perfrun.options(['stress:1', '--ini', 'HavokMultithread'])
        check(False, '--ini without = refused')
    except SystemExit:
        pass


def log_turnover() -> None:
    import shutil
    import tempfile
    d = tempfile.mkdtemp()
    try:
        log = os.path.join(d, 'EDF6VehicleCrew.log')
        with open(log, 'wb') as f:
            f.write(b'old launch\r\n')
        with open(log + '.1', 'wb') as f:
            f.write(b'previous generation\r\n')
        with open(log, 'wb') as f:
            f.write(b'(log continued: older data)\r\n')
        check(perfrun.run_log(log, (0, 0)) == b'previous generation\r\n(log continued: older data)\r\n',
              'fresh install, rotated before first read')
        with open(log, 'wb') as f:
            f.write(b'old launch\r\n')
        check(perfrun.run_log(log, (0, 0)) == b'old launch\r\n', 'an unrelated old backup is excluded')
        mark = perfrun.log_mark(log)
        with open(log, 'ab') as f:
            f.write(b'this launch\r\n')
        check(perfrun.run_log(log, mark) == b'this launch\r\n', 'no turnover: from the mark on')
        with open(log, 'ab') as f:
            f.write(b'before the rename\r\n')
        os.replace(log, log + '.1')
        with open(log, 'wb') as f:
            f.write(b'(log continued)\r\nafter\r\n')
        check(perfrun.run_log(log, mark) == b'this launch\r\nbefore the rename\r\n(log continued)\r\nafter\r\n',
              'one turnover: .log.1 from the mark, then the new log')
        os.replace(log + '.1', log + '.2')
        os.replace(log, log + '.1')
        with open(log, 'wb') as f:
            f.write(b'middle\r\n')
        check(perfrun.run_log(log, mark) == b'this launch\r\nbefore the rename\r\n(log continued)\r\nafter\r\nmiddle\r\n',
              'second backup preserves the start of the launch')
        os.replace(log + '.1', log + '.2')
        os.replace(log, log + '.1')
        with open(log, 'wb') as f:
            f.write(b'third\r\n')
        got = perfrun.run_log(log, mark)
        check(got.startswith(b'(perfrun: the log turned over more than once') and got.endswith(b'third\r\n'),
              'three turnovers: said so, what is left kept')
        check(perfrun.run_log(os.path.join(d, 'none.log'), (0, 0)) is None, 'no log: nothing')
    finally:
        shutil.rmtree(d)


def both_plugins() -> None:
    import shutil
    import tempfile
    d = tempfile.mkdtemp()
    try:
        crew = os.path.join(d, 'EDF6VehicleCrew.dll')
        open(crew, 'wb').close()
        check(perfrun.placements(crew) == (f'{crew}=Plugins/EDF6VehicleCrew.dll',), 'no AutoTurret built: the crew alone')
        turret = os.path.join(d, 'EDF6AutoTurret.dll')
        open(turret, 'wb').close()
        check(perfrun.placements(crew) == (f'{crew}=Plugins/EDF6VehicleCrew.dll', f'{turret}=Plugins/EDF6AutoTurret.dll'),
              "the same build's AutoTurret placed with it")
        check(perfrun.placements(None) == (), '--dll installed: nothing placed')
        # what the run records is what the game loads, taken before the launch
        game = os.path.join(d, 'game')
        gplugins = os.path.join(game, 'Mods', 'Plugins')
        os.makedirs(gplugins)
        with open(turret, 'wb') as f:
            f.write(b'built turret')
        got = perfrun.loaded_plugins(game, crew)
        check((got['turret'], got['turret_source'], got['turret_sha256']) ==
              (turret, 'built-alongside', perfrun.sha256(turret)), "AutoTurret built alongside: that build's recorded")
        lone = os.path.join(d, 'lone')
        os.makedirs(lone)
        lone_crew = os.path.join(lone, 'EDF6VehicleCrew.dll')
        open(lone_crew, 'wb').close()
        got = perfrun.loaded_plugins(game, lone_crew)
        check((got['turret'], got['turret_source'], got['turret_sha256']) == (None, 'none', None),
              'no AutoTurret anywhere: recorded as none, not guessed')
        game_turret = os.path.join(gplugins, 'EDF6AutoTurret.dll')
        with open(game_turret, 'wb') as f:
            f.write(b'old installed turret')
        got = perfrun.loaded_plugins(game, lone_crew)
        check((got['turret'], got['turret_source'], got['turret_sha256']) ==
              (game_turret, 'game-folder', perfrun.sha256(game_turret)),
              "no AutoTurret next to --dll: the game folder's, the one the game loads, recorded")
        with open(os.path.join(gplugins, 'EDF6VehicleCrew.dll'), 'wb') as f:
            f.write(b'installed crew')
        got = perfrun.loaded_plugins(game, None)
        check(got['turret_source'] == 'game-folder' and got['sha256'] == perfrun.sha256(
              os.path.join(gplugins, 'EDF6VehicleCrew.dll')), "--dll installed: the game folder's both")
        check(perfrun.ab_turrets(game, crew, lone_crew) is not None and
              perfrun.ab_turrets(game, lone_crew, crew) is not None,
              "--ab with the build's AutoTurret on one side only: refused")
        check(perfrun.ab_turrets(game, crew, crew) is None and perfrun.ab_turrets(game, lone_crew, lone_crew) is None,
              '--ab with AutoTurret alongside both or neither: runs')
    finally:
        shutil.rmtree(d)


def outlived_runs() -> None:
    """The game outliving a run (quit_wait passed): one_run says what was not put back for a stock mission too, and
    --restore puts back both the range mission and what drive.py placed (drive.restore_placed), under the lease."""
    import drive
    saved = (drive.game_pids, drive.run, drive.restore_placed, gen.restore_scenario, perfrun.gamedir.find_or_dev)
    calls = []
    d = tempfile.mkdtemp()
    try:
        game = os.path.join(d, 'game')
        os.makedirs(os.path.join(game, 'Mods', 'Plugins'))
        os.environ['EDF6_QUEUE_DIR'] = os.path.join(d, 'queues')
        running = []
        drive.game_pids = lambda: list(running)

        def fake_run(*a, **k):
            os.makedirs(drive.placed_dir(game), exist_ok=True)   # what it placed (the ini at least) is recorded
            running.append(1)   # the game does not leave
            return 1
        drive.run = fake_run
        import contextlib
        import io
        opts = dict(warm=1.0, cpu=1, stacks=0, interval=2, difficulty=1, ini=[], shots=False,
                    leg_timeout=2, audible=False, calls=0)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = perfrun.one_run(game, 'M001', os.path.join(d, 'out'), None, opts)
        check(rc != 0 and 'perfrun.py --restore' in out.getvalue() and 'placed plugins' in out.getvalue(),
              'a stock mission the game outlived: not put back, said so, with the one command that does')
        with open(os.path.join(d, 'out', 'run.json'), encoding='utf-8') as f:
            run = json.load(f)
        check('turret_source' in run and 'sha256' in run, 'run.json records the plugins taken before the launch')
        running.clear()
        drive.restore_placed = lambda g: calls.append(('placed', g)) or True
        gen.restore_scenario = lambda g: calls.append(('range', g)) or False
        perfrun.gamedir.find_or_dev = lambda: game
        # Recovery still works when the old build is cleaned up or gone.
        missing = os.path.join(d, 'deleted.dll')
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.main(['--restore', '--dll', missing])
        check(rc == 0 and calls == [('range', game), ('placed', game)],
              '--restore puts back the range mission and what drive.py placed')
        calls.clear()
        drive.restore_placed = lambda g: calls.append(('placed', g)) and False
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.main(['--restore'])
        check(rc == 1, '--restore fails while a placed file is left (changed by someone else)')
        # The game leaving between drive.run's own look (still there: nothing put back) and one_run's: one_run puts
        # back what the disk says is left, and a file left over fails the run.
        calls.clear()
        drive.restore_placed = lambda g: calls.append(('placed', g)) or True

        def late_exit(*a, **k):
            return 1   # drive.run saw the game, left everything; it is gone now
        drive.run = late_exit
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.one_run(game, 'M001', os.path.join(d, 'out2'), None, opts)
        check(rc == 1 and calls == [('placed', game)], 'the game gone after drive.run: one_run puts back what is left')
        calls.clear()
        drive.restore_placed = lambda g: calls.append(('placed', g)) and False
        drive.run = lambda *a, **k: 0
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = perfrun.one_run(game, 'M001', os.path.join(d, 'out3'), None, opts)
        check(rc == 1 and calls == [('placed', game)] and 'perfrun.py --restore' in out.getvalue(),
              'a placed file left over: the run fails, with the command that puts it back')
    finally:
        drive.game_pids, drive.run, drive.restore_placed, gen.restore_scenario, perfrun.gamedir.find_or_dev = saved
        import shutil
        shutil.rmtree(d, ignore_errors=True)


def rewrite_files() -> None:
    """gen.rewrite_scenario: refused before a write_scenario kept the originals; then the range's files rewritten with
    the kept originals left as they were, so restore_scenario puts back what was there before the first write."""
    with tempfile.TemporaryDirectory() as root, tempfile.TemporaryDirectory() as queues:
        os.environ['EDF6_QUEUE_DIR'] = queues
        out = gen.mission_dir(root, gen.RANGE_MISSION)
        os.makedirs(out)
        with open(os.path.join(out, 'MISSION.AC'), 'wb') as f:
            f.write(b'old script')
        saved = {k: getattr(gen, k) for k in ('installed', 'Game', '_range_files', 'without_missing',
                                              'has_mission_setup', '_write_mission')}
        scripts = iter(['first leg', 'second leg', 'third leg'])

        def fake_write(game_root, game, mission, site, text, points):
            for name, data in (('MISSION.AC', text.encode()), ('MISSION.RMPA', points)):
                with open(os.path.join(gen.mission_dir(game_root, mission), name), 'wb') as f:
                    f.write(data)
        gen.installed = lambda game_root: True
        gen.Game = lambda game_root: None
        gen.without_missing = lambda game_root, plan, *, installed_only=False: (plan, ['left out'])
        gen.has_mission_setup = lambda game, name: True
        gen._range_files = lambda game_root, game, plan: (next(scripts), b'points', [], False)
        gen._write_mission = fake_write
        try:
            plan = gen.Plan()
            plan.vehicles = {}
            plan.waves.enabled = False
            try:
                gen.rewrite_scenario(root, plan)
                check(False, 'rewrite_scenario refused before write_scenario')
            except RuntimeError:
                with open(os.path.join(out, 'MISSION.AC'), 'rb') as f:
                    check(f.read() == b'old script', 'rewrite_scenario refused before write_scenario, nothing written')
            gen._range_files = lambda game_root, game, plan: (next(scripts), b'points', [], False)
            scripts = iter(['first leg', 'second leg', 'third leg'])
            gen.write_scenario(root, plan)
            check(gen.rewrite_scenario(root, plan) == ['left out'], 'rewrite_scenario returns what was left out')
            with open(os.path.join(out, 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'second leg', 'rewrite_scenario writes the next leg\'s script')
            with open(os.path.join(gen.scenario_backup(root), 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'old script', 'the kept original is still the one from before the first leg')
            gen.rewrite_scenario(root, plan)
            check(gen.restore_scenario(root), 'restore after two rewrites')
            with open(os.path.join(out, 'MISSION.AC'), 'rb') as f:
                check(f.read() == b'old script', 'restore puts back the script from before the first leg')
            check(not os.path.exists(os.path.join(out, 'MISSION.RMPA')), 'and removes what was not there before it')
            gen.installed = lambda game_root: False
            try:
                gen.check_scenario(root, plan)
                check(False, 'check_scenario refuses a range that is not installed')
            except RuntimeError:
                check(not os.path.exists(gen.scenario_backup(root)), 'check_scenario refuses, nothing kept')
        finally:
            for k, v in saved.items():
                setattr(gen, k, v)


def legs_options() -> None:
    """The positional arguments as legs: their options, the refusals, the folders, the warm-ups, the commands."""
    import drive
    scenario, o = perfrun.options(['stress:1', 'stress:10', 'M001,key=4d@48,key=esc@57:500,warm=30,diff=2', 'RM015',
                                   '--dll', 'installed'])
    legs = o['legs']
    check(scenario == 'stress:1' and [g['scenario'] for g in legs] == ['stress:1', 'stress:10', 'M001', 'RM015'],
          'several positional arguments: the legs in order')
    check(legs[2]['keys'] == [('4d', 48.0, 300), ('esc', 57.0, 500)] and legs[2]['warm'] == 30.0
          and legs[2]['difficulty'] == 2 and legs[0]['keys'] == [] and legs[0]['warm'] is None,
          "a leg's key= (300 ms by default) / warm= / diff=, the others' none")
    check(o['keys'] == [] and o['leg_timeout'] == 900.0 and not o['next_reboot'], "legs: the run's own keys untouched")
    scenario, o = perfrun.options(['M001,key=4d@48,warm=10,diff=3', '--dll', 'installed'])
    check(scenario == 'M001' and o['keys'] == [('4d', 48.0, 300)] and o['warm'] == 10.0 and o['difficulty'] == 3
          and len(o['legs']) == 1, 'one scenario with leg options: the single run as before, its options the run\'s')
    _, o = perfrun.options(['M001', 'RM015', '--dll', 'installed', '--leg-timeout', '300', '--next-reboot'])
    check(o['leg_timeout'] == 300.0 and o['next_reboot'], '--leg-timeout S, --next-reboot')
    for bad in (['M001', 'RM015', '--dll', 'installed', '--ab', __file__, __file__],
                ['M001', 'RM015', '--dll', 'installed', '--cycle', '2'],
                ['M001', 'RM015', '--dll', 'installed', '--key', '4d@50'],
                ['M001,foo=1', '--dll', 'installed'], ['M001,warm=x', '--dll', 'installed'],
                ['M001,diff=7', '--dll', 'installed'], [',key=4d@1', '--dll', 'installed'],
                ['M001,key', '--dll', 'installed'], ['M001,key=4d', '--dll', 'installed'],
                ['M001,warm=-1', '--dll', 'installed'], ['M001,warm=nan', '--dll', 'installed'],
                ['M001,warm=inf', '--dll', 'installed'], ['M001,key=4d@nan', '--dll', 'installed'],
                ['M001,key=4d@-2', '--dll', 'installed'], ['M001,key=4d@1:0', '--dll', 'installed'],
                ['M001', '--warm', 'nan', '--dll', 'installed'], ['M001', '--warm', '-5', '--dll', 'installed'],
                ['M001', 'RM015', '--leg-timeout', '0', '--dll', 'installed'],
                ['M001', 'RM015', '--leg-timeout', 'inf', '--dll', 'installed'],
                ['M001', '--cpu', '0', '--dll', 'installed'], ['M001', '--difficulty', '9', '--dll', 'installed'],
                ['M001', '--stacks', '-1', '--dll', 'installed'],
                ['M001', '--restore'], ['--dll', 'installed']):
        try:
            perfrun.options(bad)
            check(False, f'{bad} refused')
        except SystemExit:
            check(True, f'{" ".join(bad)} refused')
    check(perfrun.leg_names([{'scenario': x} for x in ('stress:1', 'M001', 'stress:1', 'stress:1')])
          == ['stress_1', 'M001', 'stress_1-2', 'stress_1-3'], "a leg's folder: its scenario, -2 on one run twice")
    check(perfrun.warm_for('stress:1', None) == perfrun.stress_fields(1)[2] and perfrun.warm_for('stress:100', None)
          == perfrun.stress_fields(100)[2] == 90.0 and perfrun.warm_for('M001', None) == 25.0
          and perfrun.warm_for('grand', None) == 45.0 and perfrun.warm_for('stress:100', 12.0) == 12.0,
          "each leg's warm-up: its scenario's own, or the one given")
    check([perfrun.leg_mission(x) for x in ('stress:10', 'swarm:giantspider01', 'blast', 'grand', 'M001', 'RM015', '42')]
          == ['range'] * 4 + ['M001', 'RM015', '42'], "a leg's mission: range for a range scenario")
    check(drive.next_command('range', 1) == 'next range 1' and drive.next_command('M001', 2, True)
          == 'next M001 2 reboot', "a leg's `next` command")
    check(perfrun.legs_longest([40.0, 25.0], 20, 20, 900) == int(40 + 40 + 25 + 40 + 2 * 900 + 90),
          "the launch's deadline: every leg's sampling and every leg's way in (the first one's loading too)")
    check(perfrun.options(['M001,warm=0', '--dll', 'installed'])[1]['warm'] == 0.0, 'warm=0: sampled at once')


def legs_logs() -> None:
    """The autopilot's NEXT rows, and the launch's logs cut a leg each by the wall clock (past midnight too)."""
    import drive
    rows = ['[ 70.0 s] NEXT armed: M001, difficulty 1, back in by HQMain', '[ 71.0 s] CYCLE 1/1 leaving',
            '[ 90.0 s] NEXT 1 entered: the mission runs (row 1, difficulty 1, mode 0, content id 0)']
    check(drive.next_outcome(rows, 1) == 'entered' and drive.next_outcome(rows[:2], 1) is None,
          'NEXT k entered: the leg is in its mission; not yet before it')
    check(drive.next_outcome(['[ 90.0 s] NEXT 10 entered: ...'], 1) is None, 'NEXT 10 is not NEXT 1')
    check(drive.next_outcome(['[ 1.0 s] NEXT refused: a cycle or a next is already running'], 1) == 'failed'
          and drive.next_outcome(['[ 1.0 s] CYCLE failed: the script went back to the title'], 2) == 'failed',
          'NEXT refused / CYCLE failed: the leg failed')
    start = time.mktime((2026, 11, 24, 23, 59, 0, 0, 0, -1))
    data = (b'[23:58:59.900] stamped a little before the start\r\n'
            b'[23:59:10.000] PERF OBJECTS enemies 160, player team 4, friends 9\r\n'
            b'  a dump row without a stamp\r\n'
            b'[2026-11-25 00:00:40] STATS last 5s: the date first (EDF6Coop)\r\n'
            b'[00:00:30.000] PERF OBJECTS enemies 1600, player team 4, friends 9\r\n'
            b'[00:01:00.000] at the second bound\r\n')
    a, b, c = perfrun.split_log(data, start, [start + 60, start + 120])
    check(a.count(b'\r\n') == 3 and b'a little before' in a and b'without a stamp' in a and b'160,' in a,
          'the first leg: its rows, a stamp just before the start and a row without a stamp with it')
    check(b'1600' in b and b'date first' in b and b'160,' not in b, 'the second leg: past midnight, the date-first rows')
    check(c == b'[00:01:00.000] at the second bound\r\n', 'a row at a bound goes to the leg after it')
    check(perfrun.split_log(data, start, []) == [data], 'one leg: the whole log')
    # perf_report's windows over midnight: 23:59:00 + 60 s; rows before, inside (both sides of 00:00) and after
    d = tempfile.mkdtemp()
    try:
        log = os.path.join(d, 'vehiclecrew.log')
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[23:58:30.000] PERF OBJECTS enemies 1, player team 4, friends 9\n'
                    '[23:59:30.000] PERF OBJECTS enemies 10, player team 4, friends 9\n'
                    '[00:00:00.000] PERF OBJECTS enemies 20, player team 4, friends 9\n'
                    '[00:00:30.000] PERF OBJECTS enemies 1000, player team 4, friends 9\n'
                    '[00:00:00.400] PERF 300 frames, 300 steps: mean 20.0 ms (50 fps), worst 30.0 ms, 3 over 20 ms, '
                    '0 over 33 ms\n')
        objs = perf_report.read_objects(log, (start, start + 60))
        check(objs.get('enemies') == (15.0, 20), f'PERF OBJECTS over midnight: the window\'s rows only ({objs})')
        check(len(perf_report.read_perf(log, (start, start + 60))) == 1, 'PERF rows over midnight kept')
        check(perf_report.in_window(perfrun.tod(start) - 60, (start, start + 60)) is False,
              'a row a minute before the window is before it, not a day later')
    finally:
        import shutil
        shutil.rmtree(d, ignore_errors=True)


def wave_ready() -> None:
    import drive
    from unittest.mock import patch

    with tempfile.TemporaryDirectory() as d:
        log = os.path.join(d, 'vehiclecrew.log')
        fast = b'[09:10:00.500] PERFCOMBAT frames=85 steps=30 ms=500.1 worst=8.5 enemies=42 team=1 friends=12\n'
        check([m[1] for m in perfrun.WAVE_OBJECTS.finditer(fast)] == [b'42']
              and not perfrun.WAVE_OBJECTS.search(fast.replace(b'steps=30', b'steps=0')),
              'a live half-second count can start a sample, a menu cannot')
        with open(log, 'wb') as f:
            f.write(b'[00:00:00.000] PERF OBJECTS enemies 30, player team 1, friends 19\n')
        during = iter((b'[00:00:10.000] PERF OBJECTS enemies 0, player team 1, friends 4\n',
                       b'[00:00:15.000] PERF OBJECTS enemies 10, player team 1, friends 19\n'))
        polls = []

        def advance(_):
            polls.append(1)
            with open(log, 'ab') as f:
                f.write(next(during))

        with patch.object(drive, 'game_pids', return_value=[1]), patch.object(perfrun.time, 'sleep', side_effect=advance):
            ready = perfrun.wait_population(d, log, 60.0)
        check(ready is None and len(polls) == 2, 'wave readiness ignores old counts and waits for a live enemy')
        with patch.object(drive, 'game_pids', return_value=[]):
            check('exited' in perfrun.wait_population(d, log, 60.0), 'game exit stops a wait for the wave')
        with open(log, 'ab') as f:
            f.write(b'[00:00:16.000] STREAMWORLD map AF_STREAM_RANGE: pool unusable (version): not streamed\n')
        marks = {'windows': {'cpu': [0, 20]}}
        perfrun.check_wave_window(gen.Plan(), {'ini': []}, marks, log)
        check('terrain' in marks.get('error', ''), 'enemies standing on an incompatible range never validate a sample')
        import time
        end = time.mktime((2026, 1, 2, 0, 0, 20, 0, 0, -1))   # the window runs over midnight
        fall = '[%s] UNDERGROUND player 0000 went under the ground at (1.0,-24.0,2.0): the surface 9.8 m over it\n'
        for stamp, invalid in (('23:59:50.000', True), ('00:00:19.000', True), ('00:00:21.000', False)):
            with open(log, 'w', encoding='utf-8') as f:
                f.write(fall % stamp)
            marks = {'windows': {'cpu': [end - 40, end]}}
            perfrun.check_wave_window(None, {'ini': []}, marks, log)
            check(('fell through' in marks.get('error', '')) == invalid, f'a player fall at {stamp} invalidates: {invalid}')


def combat_capture() -> None:
    from pathlib import Path
    import combat_bench as cb
    import combat_remote as remote
    import hashlib
    steel = {name: name.encode() for name in remote.STEEL_BINARIES}
    entries = [f'{hashlib.sha256(blob).hexdigest()}  build/{name}' for name, blob in steel.items()]
    check(set(remote.binary_hashes(chr(10).join(entries), remote.STEEL_BINARIES)) == set(steel),
          'PVE steel includes the fleet plugin and linker map')
    try:
        remote.binary_hashes(chr(10).join(entries[:-2]), remote.STEEL_BINARIES)
    except RuntimeError:
        pass
    else:
        check(False, 'PVE steel requires the fleet plugin and matching linker map')
    payload = {name: name.encode() for name in remote.BINARIES}
    hashes = remote.binary_hashes('\n'.join(f'{hashlib.sha256(b).hexdigest()}  build/{name}' for name, b in payload.items()))
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        def fetch(paths, tmp):
            for name in paths:
                (Path(tmp)/Path(name).name).write_bytes(payload[name])
        check(remote.publish(root, hashes, fetch) == list(payload)
              and not remote.publish(root, hashes, None), 'PVE verifies all binaries before reuse, no duplicate transfer')
        first, second = remote.BINARIES[:2]
        (root/first).write_bytes(b'local')
        (root/second).write_bytes(b'local')
        payload[second] = b'bad'
        try:
            remote.publish(root, hashes, fetch)
        except RuntimeError:
            check((root/first).read_bytes() == b'local', 'a partial transfer publishes no mixed DLLs')
        else:
            check(False, 'PVE refused a corrupt cached build')
        payload[second] = second.encode()
        check(remote.publish(root, hashes, fetch) == [first, second], 'PVE repairs only changed local files')
    text = 'STREAMWORLD live on AF_STREAM_RANGE: laid\nVEH v=001 403_Tank team=2 seats=[ooo] pos=(18,1,-7)'
    check(not cb.ground_fault(text) and cb.ground_fault(text.replace(',1,', ',-598,'))
          and cb.ground_fault('') and cb.ground_fault(text + '\nSTREAMWORLD refused'),
          'combat requires live ground and tanks on it, including after a failed stream activation')
    row = ('PERFCOMBAT frames=85 steps=30 ms=500.0 worst=8.0 enemies=95 team=1 friends=36 '
           'rounds_player=8 rounds_squad=23 rounds_support=3 rounds_enemy=0 enemy_hits=4')
    layers = 'GPUFX   layers on: shots 12 blasts 2 -> particles 101, queue full 0'
    lines = ['[23:59:59.550] ' + row, '[23:59:59.600] ' + layers, '[00:00:00.050] ' + row,
             '[00:00:00.500] ' + layers.replace('101,', '203,'), '[00:00:01.550] ' + row]
    seen = cb.activity(lines, 86399.5, 1.5)
    check(seen['measured_s'] == .5 and seen['events']['rounds_player'] == 8 and seen['events']['enemy_hits'] == 4
          and seen['layers']['particles'] == 102, 'whole combat periods and particle deltas across midnight')
    check(cb.activity(lines[:2], 86399.5, 1.5)['layers']['particles'] == 0, 'a pre-existing particle total proves no new emission')
    tags = cb.activity(['[23:59:59.521] PERFHIT enemy=outside', lines[0],
                        '[23:59:59.900] PERFHIT enemy=app:/object/GIANTANT01.sgo', lines[2],
                        '[00:00:00.501] PERFHIT enemy=partial'], 86399.5, 1.5)
    check(tags['enemy_hits_by_kind'] == {'giantant01': 1}, 'attribute real hits only within completed combat periods')
    grouped = cb.activity([lines[0], '[23:59:59.900] PERFHIT enemy=app:/object/GIANTANT01.sgo',
                           '[23:59:59.911] PERFHIT enemy=giantant01 n=3', lines[2]], 86399.5, 1.5)
    check(grouped['enemy_hits_by_kind'] == {'giantant01': 4}, 'legacy grouped hit count')
    first = lines[0]+' period=10 unlisted=4 sources=-'
    second = lines[2]+' period=11 unlisted=1 sources=giantant01:3'
    third = '[00:00:00.550] '+row+' period=12 unlisted=2 sources=giantspider01:2'
    clean = cb.activity([first, second, third], 86399.5, 1.5)
    check(clean['events']['enemy_hits'] == 8 and clean['enemy_hits_by_kind'] == {'giantant01': 3, 'giantspider01': 2}
          and clean['unlisted_hits'] == 3 and clean['hit_batches'] == 2 and clean['invalid_hit_batches'] == 0,
          'two complete batches agree across midnight')
    for roster, groups in cb.ROSTERS.items():
        names = ','.join(f'{kind}:{count}' for kind, count, *_ in groups)
        all_hits = cb.activity([first, lines[2].replace('enemy_hits=4','enemy_hits=97')+' period=11 unlisted=0 sources='+names],
                               86399.5, 1.5)
        check(all_hits['enemy_hits_by_kind'] == {kind: count for kind, count, *_ in groups}
              and all_hits['unlisted_hits'] == all_hits['invalid_hit_batches'] == 0, f'attribution of five groups in {roster}')
    missing = cb.activity([first, third], 86399.5, 1.5)
    check(not missing['periods'] and missing['invalid_hit_batches'] == 1, 'no carryover across missing boundary')
    for broken in ('', 'bad', 'giantant01:2', 'giantant01:1,giantant01:2', 'giantant01:4'):
        invalid = cb.activity([first, second.replace('giantant01:3', broken), third], 86399.5, 1.5)
        check(invalid['invalid_hit_batches'] == 1 and invalid['events']['enemy_hits'] == 8
              and invalid['enemy_hits_by_kind'] == {'giantspider01': 2}, 'opaque or incomplete sources '+broken)
    duplicate = cb.activity([first, second, second, third], 86399.5, 1.5)
    check(duplicate['events']['enemy_hits'] == 8 and duplicate['enemy_hits_by_kind'] == clean['enemy_hits_by_kind'],
          'same-timestamp duplicate cannot double count a batch')
    outside = cb.activity([first, second, third], 86400., .6)
    check(outside['events']['enemy_hits'] == 4 and outside['enemy_hits_by_kind'] == {'giantspider01': 2},
          'first row is a boundary even when its source names are present')

    load = cb.activity([lines[0], lines[2]+' late=2 cpu=1.25 other=1.5',
                        '[00:00:00.550] '+row+' late=15 cpu=1.50 other=6.25'], 86399.5, 1.5)
    profile = cb.load_profile(load['periods'], 16)
    check(profile['light']['late'] == 2 and profile['busy']['frames'] == 85 and profile['busy']['missed_pct'] == 17.65
          and not cb.load_profile(seen['periods'], 16), 'correlate attacks and machine load, preserve legacy measurements')
    limit = ('PERF LIMIT step=1 late=1 n=2 crossed=1/1/0 ms=6.7 before=5.8 fence=0.8 tail=0.1 app=0.9 draw=0.2 '
             'step_ms=4.7 phases=0.2/1.5/0.9/1.9/0.2')
    stamps = ['[23:59:59.550] PERF170 frames=900', '[23:59:59.551] ' + limit, '[00:00:04.550] PERF170 frames=900',
              '[00:00:04.551] ' + limit + ' game_cpu=2/1/5.0 views=1/4.0/3.9 detail=0.7/0.1/0.6/0.2/0.3/0.01',
              '[00:00:09.550] PERF170 frames=900', '[00:00:09.552] ' + limit + ' game_cpu=1/0/3.5 views=0/0.0/0.0']
    cost = cb.activity(stamps, 86399.5, 11)['limits']['step_late']
    check(cost['n'] == 4 and cost['game_late'] == 2 and cost['game_samples'] == 3 and cost['game_cpu_late'] == 1
          and cost['game_cpu'] == 4.5 and cost['view_cpu'] == 3.9 and cost['view_wall'] == 4.0
          and cost['detailed'] == 2 and cost['bullet_batch'] == .7 and cost['perf_report'] == .01,
          'only full periods with weighted CPU observations, including missing views')
    legacy = cb.activity(stamps[:3] + ['[00:00:04.552] ' + limit], 86399.5, 11)['limits']['step_late']
    check(legacy['physics'] == .9 and 'view_cpu' not in legacy, 'original frame splits remain readable')
    particles = 'PERF PARTICLE 900 frames: 782 updates (0.9/frame, peak 21/step), 780 ran, 2 skipped (0.3%), 1 emitters capped'
    fx = cb.activity(stamps[:1] + ['[23:59:59.552] ' + particles] + stamps[2:4] +
                     ['[00:00:04.570] ' + particles], 86399.5, 11)['native_fx']
    check(fx == dict(frames=900, total=782, peak=21, ran=780, skipped=2, capped=1),
          'read actual particle skips for complete frame windows')
    setup = cb.render_setup('FRAMERATE display 160 Hz, cap 200:\nSCENEPOOL installed: 4 worker threads\n'
                            'PERF RENDER swap chain 3840x2160 0/0 Hz, 2 buffer(s), swap effect 0, flags 0x0, windowed 1, samples 8\n'
                            'HAVOKMT 7 worker threads process the physics task queue\nHAVOKMT worker threads 7 -> 4 (ini HavokWorkers=4, stock 7)')
    check(setup['scene_workers'] == setup['havok_workers'] == 4 and setup['swap_samples'] == 8
          and setup['display_hz'] == 160 and setup['cap'] == 200, 'actual worker counts, display refresh and swap chain samples')
    check(cb.render_setup('PERF CORE game=14 previous=6\nPERF CORE render=12 previous=5')['hints']
          == {'game': 14, 'render': 12}, 'verify both soft scheduler hints independently')
    game_hint = '[15:08:33.173] PERF CORE game=14 previous=10'
    render_hint = '[15:08:33.176] PERF CORE render=12 previous=1'

    def both_hints(*rows, settings=('PerfPreferCores=1',)):
        return cb.core_hints_confirmed(settings, cb.render_setup('\r\n'.join(rows))['hints'])

    check(both_hints(game_hint, '[15:08:33.176] HOOK perf present=1', render_hint)
          and both_hints(render_hint, game_hint.replace('=14 ', '=0 ')), 'timestamped startup hints, either order, including CPU zero')
    check(not both_hints(game_hint) and not both_hints(game_hint, 'PERF CORE no hint for render')
          and not both_hints(game_hint, render_hint.replace('=12 ', '=14 ')), 'missing, denied or identical hints cannot pass')
    check(not both_hints(game_hint, render_hint, game_hint) and not both_hints(game_hint, render_hint, 'PERF CORE no hint for game')
          and all(not both_hints(game_hint, render_hint.replace('=12 ', '=' + bad + ' ')) for bad in ('d', '12x', '-1', '64')),
          'ambiguous or malformed scheduler evidence cannot pass')
    check(not both_hints(game_hint, render_hint, settings=())
          and not both_hints(game_hint, render_hint, settings=('PerfPreferCores=1', 'PerfPreferCores=0')),
          'scheduler A/B needs the requested setting and matching log evidence')
    import combined_bench
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        (root/'run.json').write_text(json.dumps(dict(windows=dict(cpu=[0, 11]), start_tod=86399.5, deployed=0)))
        (root/'vehiclecrew.log').write_text('\n'.join(stamps).replace('frames=900',
            'frames=2 late=2 elapsed_ms=13.4 stepped=2 late_stepped=2 stepped_ms=13.4 catchup=0 max=6.7'))
        budget = combined_bench.summarize170(root)
        check(cb.covers_budget({'step_late': cost}, budget) and not cb.covers_budget({'draw_late': cost}, budget)
              and not cb.covers_budget({'step_late': dict(cost, tail_late=1)}, budget),
              'complete frames, step classification and crossing counts must agree with the compact budget')
    slow = 'SLOW FRAME 123 456 71.4 ms, 3 steps: app 0.4, draw 0.8, steps 13.4, fence 56.6, tail 0.0'
    events = cb.activity(['[23:59:59.520] ' + slow, '[00:00:00.500] ' + slow, '[00:00:01.500] ' + slow], 86399.5, 1.5)
    check(len(events['slow']) == 1 and events['slow'][0]['fence_ms'] == 56.6,
          'slow frame split excludes loading and subsequent stack sampling')
    for roster, groups in cb.ROSTERS.items():
        check(sum(g[1] for g in groups) == 97, f'preserve population in {roster}')
        for scale in (1, 2, 4):
            mission = cb.mission(scale, roster)
            script = mission['MISSION.AC'].decode('utf-8-sig')
            check(all(f'Preload("app:/object/{enemy}.sgo", -1)' in script and
                      f'"app:/object/{enemy}.sgo", {n*scale}, 1.0, true' in script for enemy, n, *_ in groups),
                  f'every {roster} group preloaded and scaled by {scale}')


def combat_batch() -> None:
    """Exercise the CLI, including the PVE lease and file paths. Never launch a process or contact a host."""
    from pathlib import Path
    from unittest.mock import patch
    import hashlib
    import subprocess
    import combat_bench as cb
    import combat_remote as remote
    import drive
    import gamelease
    import gamedir

    plan = ('ranger', 'wing', 'fencer')
    files = {name: ('fixture-' + name).encode() for name in remote.BINARIES}
    hashes = {name: hashlib.sha256(blob).hexdigest() for name, blob in files.items()}
    players, commands, downloads, transfers = [], [], [], []

    def capture(game, folder, seconds, crew, **kw):
        folder.mkdir(exist_ok=False, parents=True)
        players.append(kw['soldier'])
        cb.dump(folder/'run.json', dict(sha256=hashes[remote.BINARIES[0]], soldier=kw['soldier'], drive_rc=0,
                game_running=False, unrestored=[], engine_sha256='engine',
                files={path.removeprefix('Mods/'): value for path, value in hashes.items() if path.startswith('Mods/')}))
        (folder/'vehiclecrew.log').write_text('capture')
        return 0

    def result(folder, stable=True, valid=True):
        budget = dict(periods=2, passed_periods=1+int(stable), fps=181., missed_pct=.2 if stable else 2., worst_ms=9.)
        cb.dump(folder/'combat.json', dict(sha256=hashes[remote.BINARIES[0]], valid=valid, stable170=stable and valid,
                                           budget=budget, missing=[] if valid else ['contended']))
        cb.dump(folder/'budget170.json', dict(windows=[dict(passed=True),dict(passed=stable)]))
        (folder/'summary.md').write_text('report')
        return int(not valid)

    def ssh(host, command, **kw):
        commands.append(command)
        output = ''
        if host == 'fixture' and not command.startswith('test -d'):
            assert 'vm_slot.py run C:/slots/s1 token -- ' in command
        if 'sha256sum ' in command:
            output = ''.join(f'{v}  build/{k}\n' for k,v in hashes.items()).encode()
        if 'ls -1 ' in command:
            output = 'combat.json\nsummary.md\nbudget170.json\n'
        return subprocess.CompletedProcess(command, 0, stdout=output)

    def hold(args, **kw):
        from unittest.mock import Mock
        assert args[0] == 'ssh' and '1234:pylib/vm_slot.py' in args[-1]
        proc = Mock(stdin=io.StringIO(), stdout=io.StringIO('{"path":"C:/slots/s1","token":"token"}\n'))
        proc.poll.return_value = None
        return proc

    def transfer(args, **kw):
        if args[0] == 'git':
            assert args[-2:] == ['--get', 'core.autocrlf']
            return subprocess.CompletedProcess(args, 0, stdout='false')
        assert args[0] == 'scp'
        target = args[-1]
        names = [Path(arg).name for arg in args[2+len(remote.rc.SSH_OPTS):-1] if arg != '-r']
        if str(target).startswith('fixture:'):
            transfers.append(names)
        elif 'combat.json' in names:
            result(Path(target), stable=players[-1] != 'wing')
        else:
            downloads.extend(names)
            for name, blob in files.items():
                (Path(target)/Path(name).name).write_bytes(blob)
        return subprocess.CompletedProcess(args, 0)

    refs = []

    def git(*args):
        if args[0] == 'push':
            refs.append(args)
        return {('rev-parse', 'HEAD'):'1234', ('rev-parse', 'HEAD:pylib'):'abc'}.get(args,'')

    with tempfile.TemporaryDirectory() as temp, contextlib.redirect_stdout(io.StringIO()):
        root = Path(temp)
        build = root/'build'
        (build/'combat-range-abc').mkdir(parents=True)
        dll = build/remote.BINARIES[0]
        cb.dump(build/'pve-combat.json', dict(ssh='fixture', host_ssh='host', repo='repo',
                                               lease_cmd='lease', env={'EDF6_DIR':'game'}))
        with (patch.object(cb,'ROOT',root), patch.object(remote,'ROOT',root),
              patch.object(remote.rc,'ssh',ssh), patch.object(remote.rc,'_git',git),
              patch.object(remote.subprocess,'run',transfer), patch.object(remote.subprocess,'Popen',hold),
              patch.object(perfrun,'DEFAULT_DLL',str(dll)),
              patch.object(gamedir,'find_or_dev',return_value=str(root)), patch.object(cb,'collect',capture),
              patch.object(drive,'test_mount',return_value=contextlib.nullcontext()),
              patch.object(gamelease,'lease',return_value=contextlib.nullcontext()),
              patch.object(cb,'report',side_effect=result)):
            def run(name, *args):
                with patch.object(sys,'argv',['combat_bench.py','--out',str(root/name),*args]):
                    return cb.main()
            def batch(name):
                return json.loads((root/name/'batch.json').read_text('utf8'))
            cases = []
            cases.append((run('pve','--pve','--quick','--soldier','all','--repeat','2') == 0 and
                          tuple(players) == plan*2 and len(transfers) == 6 and
                          all(data == ['run.json','vehiclecrew.log'] for data in transfers) and
                          len(downloads) == 4 and sum('cmake --build' in x for x in commands) == 1 and
                          sum('lease acquire' in x for x in commands) == sum('lease release' in x for x in commands) == 1,
                          'PVE repeats transfer four binaries once, six isolated raw captures, one build and lease'))
            pve = batch('pve')
            name = 'combat-' + hashlib.sha256(str(root).encode()).hexdigest()[:12]
            cases.append((refs == [('push', '-q', 'fixture:repo', f'1234:refs/heads/slot/{name}/1234')],
                          'combat builds push only the commit-specific slot ref'))
            cases.append((pve['valid'] and not pve['stable170'] and pve['runs'][1]['failed_windows']==[2] and
                          len(pve['runs']) == 6 and (root/'pve/06-fencer/summary.md').is_file(),
                          'one missed window remains visible in a complete, valid batch'))
            cases.append((run('single','--pve') == 0 and (root/'single/combat.json').is_file() and
                          not (root/'single/batch.json').exists() and len(downloads) == 4,
                          'single PVE run keeps its original layout and reuses all four files'))
            cases.append((run('collect','--collect-only','--repeat','2') == 0 and
                          batch('collect')['stable170'] is None and batch('collect')['captured'],
                          'local capture-only series cannot claim stability before analysis'))
            launches = len(players)
            cases.append((run('unused','--report',str(root/'collect')) == 0 and
                          batch('collect')['stable170'] and len(players) == launches,
                          'local batch reanalysis reads every member without a new launch'))
            cases.append((run('regular','--quick','--soldier','all') == 0 and batch('regular')['stable170'] and
                          tuple(players[-3:]) == plan, 'local three-soldier quick run'))
            def broken(folder, soldier):
                capture(None,folder,15,dll,soldier=soldier)
                if soldier=='wing':
                    data=json.loads((folder/'run.json').read_text('utf8'))
                    cb.dump(folder/'run.json',dict(data,unrestored=['Plugins/EDF6VehicleCrew.ini']))
                return 0
            cases.append((cb.sample_batch(root/'broken',plan,broken,result) == 1 and
                          batch('broken')['remaining']==['fencer'] and not batch('broken')['valid'] and
                          not (root/'broken/03-fencer').exists(), 'restore failure stops before another game launch'))
            def capture_folder(folder, soldier):
                return capture(None,folder,15,dll,soldier=soldier)
            def contended(folder):
                return result(folder,valid='wing' not in folder.name)
            cases.append((cb.sample_batch(root/'missing',plan,capture_folder,contended) == 1 and
                          batch('missing')['complete'] and not batch('missing')['valid'] and
                          batch('missing')['runs'][1]['missing']==['contended'],
                          'an invalid measurement remains in the batch even if later rounds pass'))
            def altered(folder,soldier):
                capture_folder(folder,soldier)
                if soldier=='wing':
                    data=json.loads((folder/'run.json').read_text('utf8'))
                    data['files']['Plugins/EDF6AutoTurret.dll']='changed'
                    cb.dump(folder/'run.json',data)
                return 0
            cases.append((cb.sample_batch(root/'mixed',plan,altered,result) == 1 and
                          not batch('mixed')['valid'] and not (root/'mixed/03-fencer').exists(),
                          'a new companion plugin cannot silently enter a repeated comparison'))
    for good, label in cases:
        check(good, label)


def legs_run() -> None:
    """One launch of three legs with drive.run faked: the range written once before the launch and rewritten for the
    later range leg, the `next` commands, the keys timed from the leg's entry, each leg's slice of the log and its
    run.json, the range and the placed files put back once; summary.md's row a leg; a leg that never comes in."""
    import contextlib
    import io
    import drive
    names = ('game_pids', 'run', 'rows', 'command', 'key', 'restore_placed', 'anything_left')
    saved = {k: getattr(drive, k) for k in names}
    gsaved = {k: getattr(gen, k) for k in ('installed', 'check_scenario', 'write_scenario', 'rewrite_scenario',
                                           'restore_scenario')}
    sample_saved = perfrun._sample
    population_saved = perfrun.wait_population
    d = tempfile.mkdtemp()
    try:
        game = os.path.join(d, 'game')
        os.makedirs(os.path.join(game, 'Mods', 'Plugins'))
        os.environ['EDF6_QUEUE_DIR'] = os.path.join(d, 'queues')
        log = perfrun.plugin_log(game)
        with open(log, 'wb') as f:
            f.write(b'[00:00:00.000] an earlier launch\r\n')
        with open(os.path.join(game, 'Mods', 'Plugins', 'EDF6VehicleCrew.ini'), 'w', encoding='utf-8') as f:
            f.write('[VehicleCrew]\nTestRangeContent=4242\n')
        calls: list = []
        auto: list[str] = []
        running: list[int] = []
        enemies = {'range': 0}
        enter = ['ok']   # how a `next` goes: ok, never (no row), mode (the pack's mode not entered), wrong (difficulty)
        running_at = [0.0]   # when the first mission runs (its RUNNING row), its loading before
        targets = {'M001': (1, 0, 0), 'range': (0, 4242, 7)}   # row, content id, mode

        def stamp(text: str) -> None:
            t = int(perfrun.tod(time.time()) * 1000)   # once, truncated as the plugin's stamp: never past now
            with open(log, 'ab') as f:
                f.write(f'[{t // 3600000:02d}:{t // 60000 % 60:02d}:{t // 1000 % 60:02d}.{t % 1000:03d}] {text}\r\n'
                        .encode())

        def fake_run(game_, mission, difficulty, seconds, keep, **k):
            calls.append(('run', mission, difficulty, k.get('extra'), isinstance(k.get('gate'), drive.Gate)))
            launches.append((k['calls'], k['calls_out']))
            running.append(1)
            stamp(f'the launch: {mission}')
            row, content, mode = targets[mission]
            running_at[0] = time.time() + 0.3
            first = [f'[ 0.5 s] RANGE mode {mode} (content id {content}) made current'] if content else []
            auto[:] = first
            runs = (f'[ 9.0 s] RUNNING: the mission runs (row {row}, difficulty {difficulty}, mode {mode}, '
                    f'content id {content})')
            rows_now[0] = lambda: (auto[:len(first)] + [runs] + auto[len(first):] if time.time() >= running_at[0]
                                   else list(auto))
            k['during']()
            running.clear()
            return 0

        def fake_command(game_, text, gate=None):
            calls.append(('command', text))
            time.sleep(0.01)
            stamp(f'left for {text}')
            _, mission, diff = text.split()[:3]
            row, content, mode = targets[mission]
            n = sum(1 for c in calls if c[0] == 'command')
            if enter[0] == 'mode':
                auto.append('[ 1.0 s] RANGE no offline mode with content id 4242')
                auto.append("[ 1.0 s] SCRIPT HQMain: the pack's mode not entered, the menu as is")
            elif enter[0] in ('ok', 'wrong'):
                auto.append(f'[ 1.0 s] RANGE mode {mode} (content id {content}) made current')
                d = int(diff) + (1 if enter[0] == 'wrong' else 0)
                auto.append(f'[ 1.0 s] NEXT {n} entered: the mission runs (row {row}, difficulty {d}, mode {mode}, '
                            f'content id {content})')

        def fake_sample(out, warm, cpu_s, stacks_s, interval, marks, presentmon=None, **_):
            calls.append(('sample', os.path.basename(out), warm))
            now = time.time()
            n = 0 if enter[0] == 'ended' else enemies['range']
            stamp('PERF 300 frames, 300 steps: mean 20.0 ms (50 fps), worst 30.0 ms, 3 over 20 ms, 0 over 33 ms')
            stamp(f'PERF OBJECTS enemies {n}, player team 4, friends 9')
            with open(os.path.join(out, 'cpu.txt'), 'w') as f:
                f.write('')
            marks['pid'] = 1
            marks['windows'] = {'cpu': [now - 30, now + 0.2], 'stacks': [now + 0.2, now + 0.3]}

        def write(game_, plan):
            calls.append(('write', plan.waves.max_alive))
            enemies['range'] = plan.waves.max_alive
            return []

        def rewrite(game_, plan):
            calls.append(('rewrite', plan.waves.max_alive))
            enemies['range'] = plan.waves.max_alive
            return ['left out']
        drive.game_pids = lambda: list(running)
        drive.run = fake_run
        rows_now = [lambda: list(auto)]
        drive.rows = lambda game_: rows_now[0]()
        drive.command = fake_command
        drive.key = lambda game_, spec, ms, gate=None: calls.append(('key', spec, ms))
        drive.restore_placed = lambda game_: calls.append(('placed',)) or True
        drive.anything_left = lambda game_: False
        gen.installed = lambda game_: True
        gen.check_scenario = lambda game_, plan: calls.append(('check', plan.waves.max_alive)) or []
        gen.write_scenario = write
        gen.rewrite_scenario = rewrite
        gen.restore_scenario = lambda game_: calls.append(('restore',)) or True
        perfrun._sample = fake_sample

        def fake_population(game_, log_, timeout, gate, want=1):
            calls.append(('population',))
            return 'no live enemy wave' if enter[0] == 'empty' else None

        perfrun.wait_population = fake_population
        launches = []
        _, opts = perfrun.options(['stress:1', 'M001,key=4d@0.1,diff=3', 'stress:10,warm=7', '--dll', 'installed',
                                   '--warm', '5', '--calls', '2', '--ini', 'D3DCalls=1'])
        out = os.path.join(d, 'out')
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.multi_run(game, opts['legs'], out, None, opts)
        check(rc == 0, 'three legs: the run passes')
        check(launches == [(2, os.path.join(out, 'd3d-calls'))], 'multi_run forwards the requested mode and output folder')
        order = [c for c in calls if c[0] != 'key']
        check(order == [('check', 160), ('check', 1600), ('write', 160), ('run', 'range', 1, ('running',), True),
                        ('population',), ('sample', 'stress_1', 5.0), ('command', 'next M001 3'), ('sample', 'M001', 5.0),
                        ('rewrite', 1600), ('command', 'next range 1'), ('population',), ('sample', 'stress_10', 7.0),
                        ('restore',), ('placed',)],
              'every range leg checked before the launch, written once, rewritten for the later range leg, `next` '
              'for each later leg, put back once at the end')
        check(('key', '4d', 300) in calls, "the M001 leg's key held")
        dirs = [os.path.join(out, n) for n in ('stress_1', 'M001', 'stress_10')]
        runs = []
        for x in dirs:
            with open(os.path.join(x, 'run.json'), encoding='utf-8') as f:
                runs.append(json.load(f))
        check([r['d3dCalls'] for r in runs] == [1, 1, 1], 'all legs report the ini override used at launch')
        check([r['scenario'] for r in runs] == ['stress:1', 'M001', 'stress:10'] and [r['leg'] for r in runs]
              == [1, 2, 3] and runs[1]['difficulty'] == 3 and runs[2]['skipped'] == ['left out']
              and all('cpu' in r['windows'] for r in runs) and 'asked' in runs[1] and 'asked' not in runs[0],
              "each leg's run.json: its scenario, difficulty, windows, when its `next` was handed")
        check(runs[1]['keys_held'][0][:3] == ['4d', 0.1, 300], "the leg's key held, timed from its entry")
        check(runs[0]['entered'] >= running_at[0],
              "the first leg clocks entry from the RUNNING row")
        check(runs[0]['population_ready'] >= runs[0]['entered'] and 'population_ready' not in runs[1],
              'only a wave leg waits for population before warm-up')
        with open(os.path.join(dirs[0], 'run.json'), encoding='utf-8') as f:
            first = json.load(f)
        with open(os.path.join(dirs[0], 'run.json'), 'w', encoding='utf-8') as f:
            json.dump(dict(first, error='rip_sampler (stacks) exit 5: denied'), f)
        row0 = perfrun.legs_table(dirs).splitlines()[2]
        check(row0.endswith('| **ERROR** rip_sampler (stacks) exit 5: denied |') and '| 20.00 |' in row0,
              "summary.md: a sampled leg with an error says so in its row")
        with open(os.path.join(dirs[0], 'run.json'), 'w', encoding='utf-8') as f:
            json.dump(first, f)
        slices = []
        for x in dirs:
            with open(os.path.join(x, 'vehiclecrew.log'), 'rb') as f:
                slices.append(f.read())
        check(b'the launch' in slices[0] and b'an earlier launch' not in slices[0]
              and b'left for next M001' in slices[1] and b'left for next range' in slices[2]
              and b'enemies 1600' in slices[2] and b'enemies 1600' not in slices[0] + slices[1],
              "each leg's part of this launch's log: its leaving, its loading, its rows")
        with open(os.path.join(out, 'vehiclecrew.log'), 'rb') as f:
            check(f.read() == b''.join(slices), "the whole launch's log kept beside the legs'")
        table = perfrun.legs_table(dirs)
        lines = table.splitlines()
        check(len(lines) == 5 and lines[2].startswith('| stress_1 | stress:1 | 5 | 20.00 | 50.0 | 1.00% | 1.00 |')
              and 'enemies 160 (max 160)' in lines[2] and 'enemies 1600 (max 1600)' in lines[4]
              and 'enemies 160 ' in lines[3], "summary.md: a row a leg, each leg's frames and objects")
        with open(os.path.join(dirs[0], 'report.md'), 'w', encoding='utf-8') as f:
            f.write("the plugin's own work (not the game's own under a hook that only calls through): 4.2%, 0.8 ms/frame\n")
        check('| 4.2% |' in perfrun.legs_table(dirs).splitlines()[2], "summary.md: the plugin's own work from report.md")
        calls.clear()
        enter[0] = 'empty'
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.multi_run(game, opts['legs'], os.path.join(d, 'out-empty'), None, opts)
        check(rc == 1 and ('population',) in calls and not any(c[0] == 'sample' for c in calls)
              and ('restore',) in calls, 'an empty wave leg never samples and restores the range')
        calls.clear()
        enter[0] = 'ended'
        out = os.path.join(d, 'out-ended')
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.multi_run(game, opts['legs'][:1], out, None, opts)
        with open(os.path.join(out, 'stress_1', 'run.json'), encoding='utf-8') as f:
            bad = json.load(f)
        check(rc == 1 and 'cpu' in bad['windows'] and 'no live enemies' in bad['error'] and ('restore',) in calls,
              'an initially populated battle that empties before measurement is not a valid sample')
        # a leg that never comes in: the run ends there, failed, everything still put back
        calls.clear()
        auto.clear()
        enter[0] = 'never'
        opts['leg_timeout'] = 2.0   # the first leg's RUNNING comes 0.3 s in: in time; the second leg's never
        out = os.path.join(d, 'out2')
        with contextlib.redirect_stdout(io.StringIO()) as said:
            rc = perfrun.multi_run(game, opts['legs'], out, None, opts)
        check(rc == 1 and ('restore',) in calls and ('placed',) in calls and not any(c[0] == 'rewrite' for c in calls)
              and 'not sampled' in said.getvalue(), 'a leg not in its mission in time: failed, the run ends, put back')
        with open(os.path.join(out, 'M001', 'run.json'), encoding='utf-8') as f:
            check('--leg-timeout' in json.load(f)['error'], "the leg's run.json says why")
        table = perfrun.legs_table([os.path.join(out, n) for n in ('stress_1', 'M001', 'stress_10')]).splitlines()
        check('not sampled: next 1 not in its mission' in table[3] and 'not sampled: not reached' in table[4]
              and table[3].endswith('| **ERROR** next 1 not in its mission 2 s after it was asked (--leg-timeout) |')
              and table[4].endswith('| **ERROR** not sampled |'), 'summary.md: why a leg has no numbers, marked')
        # the pack's mode not entered: the leg failed at once, not after --leg-timeout
        for how, want in (('mode', "failed: [ 1.0 s] SCRIPT HQMain: the pack's mode not entered"),
                          ('wrong', 'next 1 entered another mission than M001 (difficulty 3): difficulty 4, not 3')):
            calls.clear()
            enter[0] = how
            opts['leg_timeout'] = 900.0
            out = os.path.join(d, 'out-' + how)
            t0 = time.time()
            with contextlib.redirect_stdout(io.StringIO()):
                rc = perfrun.multi_run(game, opts['legs'], out, None, opts)
            with open(os.path.join(out, 'M001', 'run.json'), encoding='utf-8') as f:
                why = json.load(f).get('error', '')
            check(rc == 1 and time.time() - t0 < 30 and want in why and ('placed',) in calls,
                  f'a `next` that {how}: the leg failed at once ({why!r}), the run ended and put back')
    finally:
        for k, v in saved.items():
            setattr(drive, k, v)
        for k, v in gsaved.items():
            setattr(gen, k, v)
        perfrun._sample = sample_saved
        perfrun.wait_population = population_saved
        import shutil
        shutil.rmtree(d, ignore_errors=True)


def contention_run() -> None:
    """A clean window with the machine busy and other processes on its cores is flagged; one with the game alone, a
    machine with cores to spare, or no machine numbers is not."""
    m = {'machine': {'cores': 16, 'busy_cores': 15.5}}
    check('contended' in (perfrun.contention(m, 250.0) or ''), 'busy machine, others 13 cores: contended')
    check(perfrun.contention(m, 1500.0) is None, 'the game itself on 15 cores: not contended')
    check(perfrun.contention({'machine': {'cores': 16, 'busy_cores': 8.0}}, 100.0) is None, 'cores to spare: not')
    check(perfrun.contention({}, 100.0) is None, 'no machine numbers: not known, not flagged')
    t = perfrun.machine_times()
    check(t is None or (t[1] >= t[0] >= 0), 'machine_times: busy within all')


def flip_run() -> None:
    """--flip: one launch, A then B, B, A as stay legs (no `next`, no population wait, a short stack window, STAY_SETTLE s
    of warm-up), each stay leg's ini written over the launch's (B with the flip, A the launch's again), the variants in
    run.json; flip_table's means a variant; drive.replace_placed keeps restore_placed putting the original back."""
    import contextlib
    import io
    import drive
    # Debug=0: no object rows to wait on or check (legs_run covers those); the A/B's own steps only
    _, opts = perfrun.options(['stress:1', '--flip', 'ObjectUpdateMT=0;NpcParallelThink=0', '--dll', 'installed',
                               '--ini', 'Debug=0'])
    check(opts['cpu'] == perfrun.FLIP_CPU and [(x['name'], x['variant'], x['stay']) for x in opts['legs']] ==
          [('stress_1-A1', 'A', False), ('stress_1-B1', 'B', True), ('stress_1-B2', 'B', True),
           ('stress_1-A2', 'A', True)], '--flip: A as given, then B / B / A stay legs (ABBA), its own clean window')
    for bad in (['stress:1,stay'], ['stress:1', '--flip', 'x'], ['stress:1', '--flip', 'A=1', '--cycle', '2']):
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                perfrun.options(bad)
            check(False, f'{bad} refused')
        except SystemExit:
            pass
    names = ('game_pids', 'run', 'rows', 'command', 'replace_placed', 'restore_placed', 'anything_left')
    saved = {k: getattr(drive, k) for k in names}
    gsaved = {k: getattr(gen, k) for k in ('installed', 'check_scenario', 'write_scenario', 'restore_scenario',
                                      'rewrite_scenario')}
    sample_saved, population_saved = perfrun._sample, perfrun.wait_population
    d = tempfile.mkdtemp()
    try:
        game = os.path.join(d, 'game')
        os.makedirs(os.path.join(game, 'Mods', 'Plugins'))
        os.environ['EDF6_QUEUE_DIR'] = os.path.join(d, 'queues')
        with open(os.path.join(game, 'Mods', 'Plugins', 'EDF6VehicleCrew.ini'), 'w', encoding='utf-8') as f:
            f.write('[VehicleCrew]\nObjectUpdateMT=1\nNpcParallelThink=1\n')
        calls: list = []
        running: list[int] = []

        def fake_run(game_, mission, difficulty, seconds, keep, **k):
            calls.append(('run', k.get('ini')))
            running.append(1)
            k['during']()
            running.clear()
            return 0

        def fake_sample(out, warm, cpu_s, stacks_s, interval, marks, presentmon=None, **_):
            calls.append(('sample', os.path.basename(out), warm, cpu_s, stacks_s))
            marks['pid'] = 1
            marks['windows'] = {'cpu': [time.time() - cpu_s, time.time()]}
        drive.game_pids = lambda: list(running)
        drive.run = fake_run
        drive.rows = lambda game_: ['[ 9.0 s] RUNNING: the mission runs (row 0, difficulty 1, mode 7, content id 0)']
        drive.command = lambda *a, **k: calls.append(('command',))
        reload = [True]   # the plugin answers a written ini with its CONFIG reloaded row

        def fake_replace(game_, dest, payload):
            calls.append(('ini', dest, payload.decode()))
            if reload[0]:
                with open(perfrun.plugin_log(game_), 'ab') as f:
                    f.write(b'[00:00:01.000] CONFIG reloaded (the write time changed)\r\n')
        drive.replace_placed = fake_replace
        drive.restore_placed = lambda game_: calls.append(('placed',)) or True
        drive.anything_left = lambda game_: False
        gen.installed = lambda game_: True
        gen.check_scenario = lambda game_, plan: []
        gen.write_scenario = gen.rewrite_scenario = lambda game_, plan: []
        gen.restore_scenario = lambda game_: True
        perfrun._sample = fake_sample
        perfrun.wait_population = lambda *a, **k: calls.append(('population',)) or None
        out = os.path.join(d, 'out')
        with contextlib.redirect_stdout(io.StringIO()):
            rc = perfrun.multi_run(game, opts['legs'], out, None, opts)
        check(rc == 0, '--flip: the run passes')
        samples = [c for c in calls if c[0] == 'sample']
        check([c[1] for c in samples] == ['stress_1-A1', 'stress_1-B1', 'stress_1-B2', 'stress_1-A2']
              and samples[0][4] == 20 and all(c[4] == perfrun.FLIP_STACKS and c[2] == perfrun.STAY_SETTLE
                                              for c in samples[1:])
              and all(c[3] == perfrun.FLIP_CPU for c in samples), 'stay legs: settle only, the same clean window, '
              'a short stack window')
        check(('command',) not in calls and ('population',) not in calls, 'stay legs: no `next`')
        inis = [c for c in calls if c[0] == 'ini']
        check(len(inis) == 3 and all(c[1] == perfrun.INI_DEST for c in inis)
              and 'ObjectUpdateMT=0' in inis[0][2] and 'NpcParallelThink=0' in inis[0][2]
              and 'ObjectUpdateMT=1' in inis[2][2] and 'NpcParallelThink=1' in inis[2][2] and 'PerfProbe=1' in inis[2][2]
              and inis[0][2] == inis[1][2], 'B: the flip over the launch ini; A: the launch ini again')
        runs = []
        for n in ('stress_1-A1', 'stress_1-B1', 'stress_1-A2', 'stress_1-B2'):
            with open(os.path.join(out, n, 'run.json'), encoding='utf-8') as f:
                runs.append(json.load(f))
            with open(os.path.join(out, n, 'metrics.json'), 'w', encoding='utf-8') as f:
                v = 10.0 if n[-2] == 'A' else 20.0
                json.dump({'frames': {'mean_ms': v}, 'objects': {'enemies': [100.0, 100]},
                           'phases': {'pre_update ms/step': v / 2}}, f)
        calls.clear()
        reload[0] = False
        saved_timeout, perfrun.RELOAD_TIMEOUT = perfrun.RELOAD_TIMEOUT, 0.5
        with contextlib.redirect_stdout(io.StringIO()):
            bad = perfrun.multi_run(game, opts['legs'], os.path.join(d, 'out-noreload'), None, opts)
        perfrun.RELOAD_TIMEOUT = saved_timeout
        with open(os.path.join(d, 'out-noreload', 'stress_1-B1', 'run.json'), encoding='utf-8') as f:
            why = json.load(f).get('error', '')
        check(bad == 1 and 'did not reload the ini' in why and
              [c[1] for c in calls if c[0] == 'sample'] == ['stress_1-A1'],
              'a stay leg the plugin never reloaded for: failed, not sampled as if it were B')
        # two scenarios: the second's A1 is the launch's first `next` (NEXT 1), its three stay legs before it none
        _, two = perfrun.options(['stress:1', 'stress:2', '--flip', 'ObjectUpdateMT=0', '--dll', 'installed',
                                  '--ini', 'Debug=0'])
        auto = ['[ 9.0 s] RUNNING: the mission runs (row 0, difficulty 1, mode 7, content id 0)']
        drive.rows = lambda game_: list(auto)
        drive.command = lambda *a, **k: (calls.append(('command',)), auto.append(
            f"[ 1.0 s] NEXT {sum(1 for c in calls if c[0] == 'command')} entered: the mission runs (row 0, "
            'difficulty 1, mode 7, content id 0)'))
        calls.clear()
        reload[0] = True
        two['leg_timeout'] = 2.0
        with contextlib.redirect_stdout(io.StringIO()):
            rc2 = perfrun.multi_run(game, two['legs'], os.path.join(d, 'out-two'), None, two)
        check(rc2 == 0 and [c[1] for c in calls if c[0] == 'sample'] ==
              [f'stress_{n}-{v}' for n in (1, 2) for v in ('A1', 'B1', 'B2', 'A2')] and
              calls.count(('command',)) == 1, 'a second scenario after stay legs: in by NEXT 1, not NEXT 4')
        check([r['variant'] for r in runs] == ['A', 'B', 'A', 'B'] and [r['stay'] for r in runs] ==
              [False, True, True, True] and all('asked' in r for r in runs[1:]), "run.json: the leg's variant, stay")
        table = perf_report.flip_table([os.path.join(out, n) for n in ('stress_1-A1', 'stress_1-B1', 'stress_1-A2',
                                                                        'stress_1-B2')], opts['flip'])
        row = table.splitlines()[-1]
        check(row.startswith('| stress:1 | 2 / 2 | 100 / 100 | 10.00 / 20.00 (200%) |') and '5.00 / 10.00 (200%)' in row,
              f'flip_table: the means a variant and B as a share of A ({row})')
    finally:
        for k, v in saved.items():
            setattr(drive, k, v)
        for k, v in gsaved.items():
            setattr(gen, k, v)
        perfrun._sample, perfrun.wait_population = sample_saved, population_saved
    # the placed ini rewritten mid-run, then put back byte for byte
    pids = drive.game_pids
    try:
        drive.game_pids = lambda: []
        game = os.path.join(d, 'game2')
        os.makedirs(os.path.join(game, 'Mods', 'Plugins'))
        path = os.path.join(game, 'Mods', 'Plugins', 'EDF6VehicleCrew.ini')
        with open(path, 'wb') as f:
            f.write(b'original')
        with contextlib.redirect_stdout(io.StringIO()):
            drive.place_file(game, perfrun.INI_DEST, b'launch')
            drive.replace_placed(game, perfrun.INI_DEST, b'flipped')
            with open(path, 'rb') as f:
                now = f.read()
            whole = drive.restore_placed(game)
        with open(path, 'rb') as f:
            check(now == b'flipped' and whole and f.read() == b'original', 'replace_placed: restored byte for byte')
    finally:
        drive.game_pids = pids
        import shutil
        shutil.rmtree(d, ignore_errors=True)


def flip_unfit() -> None:
    """ABBA samples belong to (scenario, group, round), even when one folder is unreadable."""
    with tempfile.TemporaryDirectory() as directory:
        def leg(name, value, **fields):
            d = Path(directory) / name
            d.mkdir(exist_ok=True)
            variant = 'A' if '-A' in name else 'B'
            (d/'run.json').write_text(json.dumps(dict(scenario='stress:1', variant=variant, **fields)), encoding='utf-8')
            (d/'metrics.json').write_text(json.dumps({'frames': {'mean_ms': value}}), encoding='utf-8')
            return d

        a1 = leg('stress_1-A1', 100)
        b1 = leg('stress_1-B1', 200, key_error='missed fire')
        b2 = leg('stress_1-B2', 6)
        a2 = leg('stress_1-A2', 3)
        dirs = [a1, b1, b2, a2]
        table = perf_report.flip_table(dirs, ['ScenePool=0'])
        check('| stress:1 | 1 / 1 |  /  | 3.00 / 6.00 (200%) |' in table and
              '- left out: stress:1 pair 1: missed fire' in table, 'a missed key excludes the whole flip pair')
        held = {'want': 1500, 'mean': 1200, 'max': 1300, 'held': False}
        leg(a2.name, 3, population=held)
        table = perf_report.flip_table(dirs, [])
        check('| stress:1 | 0 / 0 |' in table and 'pair 2: population not held' in table and '100.00' not in table,
              'population loss and a missed key leave no pairs')
        leg(b1.name, 200)
        table = perf_report.flip_table(dirs, [])
        check('1 / 1' in table and '100.00 / 200.00' in table and '3.00' not in table, 'only the first pair is now valid')
        leg(a2.name, 3)
        (b2/'run.json').unlink()
        odd = Path(directory) / 'odd'
        odd.mkdir()
        table = perf_report.flip_table([b2, odd, a1, b1, a2], [])
        check('1 / 1' in table and 'left out: stress:1 pair 2: no run.json' in table and
              'left out: 未知 odd: no run.json' in table, 'identify missing metadata by folder, or report it unassigned')
        table = perf_report.flip_table([a1, b1, a2], [])
        check('1 / 1' in table and 'pair 2: no B run folder' in table, 'a missing directory does not slide the pairs')

        # Group 0 and 2 of a launch ask for the same scenario with different settings.
        a = leg('stress_1-A1-2', 40, group=2)
        b = leg('stress_1-B1-2', 50, group=2)
        table = perf_report.flip_table([a1, b1, a, b], [])
        check('| stress:1 #3 | 1 / 1 |  /  | 40.00 / 50.00 (125%) |' in table and
              '100.00 / 200.00' in table and 'left out' not in table, 'perfrun group ids separate repeated scenarios')
        (b/'run.json').write_text('{', encoding='utf-8')
        (a/'metrics.json').unlink()
        table = perf_report.flip_table([b, a, a1, b1], [])
        check('left out: stress:1 #3 pair 1: no metrics; no run.json' in table and
              '100.00 / 200.00' in table, 'folder suffix resolves missing metadata in repeated groups, A before B')
        table = perf_report.flip_table([leg('first-A', 1), leg('first-B', 5), leg('next-B', 9, drive_rc=2),
                                        leg('next-A', 8)], [])
        check('1.00 / 5.00' in table and 'pair 2:' in table and 'drive.py exit 2' in table,
              'older folder names pair by variant order')
        # Both rounds have valid frame metrics but their step counters are disjoint.
        leg(b2.name, 6)
        for folder, value in ((a1, 8), (b2, 4)):
            (folder/'metrics.json').write_text(json.dumps({'frames': {'mean_ms': value},
                                                           'frame_split': {'a step': value}}), encoding='utf-8')
        table = perf_report.flip_table(dirs, [])
        check('2 / 2' in table and '8.00 / 4.00' not in table, 'optional counters may not pair across rounds')
        table = perf_report.flip_table([a1, a1, b1], [])
        check('0 / 0' in table and 'duplicate A' in table, 'duplicate inputs cannot replace missing evidence')
        for folder, side in ((a1, 'B'), (b1, 'A')):
            (folder/'run.json').write_text(json.dumps(dict(scenario='stress:1', variant=side)), encoding='utf-8')
        table = perf_report.flip_table([a1, b1], [])
        check('0 / 0' in table and 'variant does not match' in table, 'interchanged sidecars cannot reverse the result')


def ab_unfit() -> None:
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        start = time.mktime((2026, 12, 30, 9, 30, 0, 0, 0, -1))
        (root/'run.json').write_text(json.dumps(dict(variant='B', windows={'cpu': [start, start+15]}, drive_rc=1)),
                                     encoding='utf-8')
        (root/'vehiclecrew.log').write_text('[09:30:10.000] PERF 300 frames: mean 16.7 ms (60 fps), worst 30.0 ms, '
                                            '6 over 20 ms, 0 over 33 ms\n', encoding='utf-8')
        with contextlib.redirect_stdout(io.StringIO()) as stdout:
            code = perf_report.main(['--ab', folder])
        table = stdout.getvalue()
        check(code == 0 and f'| B | {root.name} (unusable) | 16.70 |' in table and
              f'- unusable: {root.name}: the run failed (drive.py exit 1)' in table,
              'A/B keeps the failed sample for inspection but marks its status and cause')


def hitch_rows() -> None:
    """HITCH rows (src/perf_probe.cpp, a frame of 1 s and more), made from the plugin's own format, and their cause
    (perf_report.hitch_cause): the game thread computing, starved by other processes, or waiting with the machine free.
    2026-12-01 live run 3: 12-38 s frames while other sessions built; the rows now say which."""
    hitch = c_format('src/perf_probe.cpp', 'HITCH %lld %lld')
    with tempfile.TemporaryDirectory() as d:
        log = os.path.join(d, 'vehiclecrew.log')
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[01:54:43.100] ' + hitch % (100, 200, 17611.4, 3, 300.0, 0.4, 15.6, 16) + '\n')    # starved
            f.write('[01:54:50.000] ' + hitch % (300, 400, 2000.0, 1, 1800.0, 1.2, 3.0, 16) + '\n')     # computing
            f.write('[01:55:00.000] ' + hitch % (500, 600, 3000.0, 1, 20.0, 0.3, 2.0, 16) + '\n')       # waiting
            # the machine busy but mostly by the game itself: not starved
            f.write('[01:55:10.000] ' + hitch % (700, 800, 1500.0, 2, 100.0, 14.8, 15.5, 16) + '\n')
            f.write('[01:55:12.000] SLOW FRAME 700 800 1500.0 ms, 2 steps\n')
        h = perf_report.read_hitches(log)
        check([x['cause'] for x in h] == ['starved', 'computing', 'waiting', 'waiting'],
              'HITCH causes: starved / computing / waiting, the game\'s own load not counted as others\'')
        check(h[0]['at'] == '01:54:43.100' and h[0]['begin'] == 100 and h[0]['end'] == 200 and h[0]['ms'] == 17611.4
              and h[0]['steps'] == 3 and h[0]['thread_ms'] == 300.0 and h[0]['cores'] == 16,
              'HITCH row fields read back from the plugin\'s format')
        check(perf_report.read_slow(log) == [(700, 800, 1500.0, 2, None)], 'HITCH rows not read as SLOW FRAME rows')
        lines = perf_report.hitch_lines(h)
        check(lines[-1] == 'computing 1, starved 1, waiting 2' and len(lines) == 5, 'HITCH summary counts by cause')
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = perf_report.main(['--hitches', log])
        check(rc == 0 and 'starved' in out.getvalue(), 'perf_report --hitches prints the causes')


def loadtime_rows() -> None:
    """LOADTIME rows (src/loadtime.cpp, one block a mission load) read back by perf_report --loadtime: the load's time,
    its stages, the workers by kind, the process and the caches, then each column's growth a load."""
    source = open(os.path.join(ROOT, 'src', 'loadtime.cpp'), encoding='utf-8').read()
    for head in ('LOADTIME mission=%d n=%u ms=%.0f from=%s', 'LOADTIME stage preload ms=', 'LOADTIME stage worker ext=%s',
                 'LOADTIME stage worker-total n=%u ms=%.0f wall=%.0f', 'LOADTIME slow %.0f %ls',
                 'LOADTIME process cpu_ms=', 'LOADTIME caches vs=%zu vs_dup=%zu ps=%zu ps_dup=%zu il=%zu il_dup=%zu',
                 'LOADTIME first10s frames=%u worst=%.1f over50=%u over100=%u'):
        check(head in source, "the LOADTIME row perf_report reads is the plugin's: " + head)
    with tempfile.TemporaryDirectory() as d:
        log = os.path.join(d, 'EDF6VehicleCrew.log')
        with open(log, 'w', encoding='utf-8') as f:
            f.write('[01:00:00.000] LOADTIME first10s frames=9 worst=1.0 over50=0 over100=0\n')   # before any load
            for n in range(1, 6):
                f.write(f'[01:0{n}:00.000] LOADTIME mission=3 n={n} ms={1000 + 100 * n} from=release\n')
                f.write(f'[01:0{n}:00.000] LOADTIME stage preload ms={200 + n} (the player preload)\n')
                f.write(f'[01:0{n}:00.000] LOADTIME stage worker ext=MDB n=10 ms={50 * n}\n')
                f.write(f'[01:0{n}:00.000] LOADTIME stage worker-total n=12 ms={60 * n} wall=900\n')
                f.write(f'[01:0{n}:00.000] LOADTIME slow 40 MISSION/Res/a b.mdb\n')
                f.write(f'[01:0{n}:00.000] LOADTIME process cpu_ms=300 io_read_mb=5 private_mb=2000 handles=900\n')
                f.write(f'[01:0{n}:00.000] LOADTIME caches vs={100 + 10 * n} vs_dup=0 ps=80 ps_dup=0 il={30 + 5 * n} '
                        'il_dup=0 sampler=4 resmap=50 inflight=0 banks=3 bankcache=2 loaders=1 rmpa=0 keyfix=4\n')
                f.write(f'[01:0{n}:10.000] LOADTIME first10s frames=500 worst={80 + n}.5 over50=2 over100=0\n')
        loads = perf_report.read_loadtime(log)
        check(len(loads) == 5 and loads[0]['n'] == 1 and loads[4]['ms'] == 1500.0 and loads[0]['from'] == 'release',
              'LOADTIME heads: one load each, the earlier first10s not taken for one')
        check(loads[1]['stage_preload'] == 202.0 and loads[1]['kinds'] == {'MDB': (10, 100.0)} and
              loads[1]['worker_ms'] == 120.0 and loads[1]['wall'] == 900.0 and loads[1]['slow'] == [(40.0, 'MISSION/Res/a b.mdb')],
              'LOADTIME stages, workers by kind and the slowest read back')
        check(loads[2]['il'] == 45.0 and loads[2]['private_mb'] == 2000.0 and loads[2]['first_worst'] == 83.5,
              'LOADTIME process, caches and first 10 s read back')
        table = perf_report.loadtime_table(log)
        check('ms +100.0' in table and 'il +5.0' in table and 'vs +10.0' in table and 'MDB' in table,
              'LOADTIME growth a load from the second on: ' + table.splitlines()[-2])
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = perf_report.main(['--loadtime', log, os.path.join(d, 'none.log')])
        check(rc == 0 and 'none.log: no LOADTIME rows' in out.getvalue(), 'perf_report --loadtime prints each log')


def rotation_run() -> None:
    """--rotate: the ini that lets the plugin switch the items, a long window without stacks, one verdict an item from its log."""
    from step_ab_report_test import fixture
    for items, bits in ((['wheels', 'seats'], 384), (['units'], 1024), (['wheels', 'seats', 'units'], 1408)):
        _, units = perfrun.options(['bench:1500', '--dll', 'installed', *(a for n in items for a in ('--rotate', n + '=0.5'))])
        check(units['ini'] == [f'StepAb={bits}', 'UnitDecideMT=1'] and units['rotate'] == dict.fromkeys(items, 0.5),
              'independent and joint unit turns use a single shared switch')
    _, sound = perfrun.options(['bench:2000', '--dll', 'installed', '--rotate', 'sound=1.15'])
    check(sound['rotate'] == {'sound': 1.15} and sound['ini'] == ['StepAb=512', 'SoundAsync=1'],
          '--rotate accepts the measurement-only sound switch')
    scenario, o = perfrun.options(['bench:1500', '--dll', 'installed', '--rotate', 'crowdPose=0.8', '--rotate', 'teamWake=0.25',
                                   '--ini', 'X=1'])
    check(scenario == 'bench:1500' and o['ini'] == ['StepAb=17', 'CrowdPose=1', 'TeamWakeFast=1', 'X=1'] and
          (o['cpu'], o['stacks']) == (perfrun.ROTATE_CPU, 0) and o['rotate'] == {'crowdPose': 0.8, 'teamWake': 0.25},
          '--rotate: StepAb, each item switched on, watched long, nothing suspended')
    for bad in (['M001', 'RM015'], ['M001', '--stop', 'step<=20'], ['M001', '--flip', 'A=1'], ['M001', '--cycle', '2'],
                ['M001', '--rotate', 'enlist=1'], ['M001', '--rotate', 'pose=1']):
        try:
            perfrun.options([*bad, '--dll', 'installed', '--rotate', 'crowdPose=1'])
            check(False, f'{bad} refused with --rotate')
        except SystemExit:
            pass
    with tempfile.TemporaryDirectory() as d:
        with open(os.path.join(d, 'vehiclecrew.log'), 'w', encoding='utf-8') as f:
            f.writelines(fixture(['crowdPose', 'teamWake'], 14, saves={'crowdPose': 1, 'teamWake': 0.1}))
        busy = {'limit': 600, 'waited': 2, 'voided': 0, 'over': None, 'pauses': [{'cause': 'cpu', 'at': 1041.5, 'seconds': 1.5}]}
        with contextlib.redirect_stdout(io.StringIO()) as said:
            code = perfrun.rotation(d, {'busy': busy, 'population': {'want': 1500, 'mean': 1200, 'held': False}}, o['rotate'])
        text = said.getvalue()
        check(code == 1 and text.startswith('本局判定作废') and 'pairs 12, 停止线 0.8: 过' in text and '停止线 0.25: 不过' in text and '(1 in a busy pause)' in text and
              'mean 1200 of 1500' in text and 'Sampling paused 1 times' in text, 'the verdicts, without the busy segment: ' + text)
        with contextlib.redirect_stdout(io.StringIO()):
            check(perfrun.rotation(d, {'error': 'x'}, {'crowdPose': 0.8}) == 1, 'a failed run is no pass')
            check(perfrun.rotation(d, {}, {'crowdPose': 0.8}) == 0, 'every line passed')
        for run, reason in (({'key_error': 'missed fire'}, 'missed fire'), ({'drive_rc': 1}, 'drive.py exit 1'),
                            ({'error': 'sample interrupted'}, 'the run failed: sample interrupted')):
            with contextlib.redirect_stdout(io.StringIO()) as stdout:
                code = perfrun.rotation(d, run, {'crowdPose': 0.8})
            written = (Path(d)/'rotation.md').read_text(encoding='utf-8')
            check(code == 1 and stdout.getvalue().startswith(written) and written.startswith('本局判定作废') and
                  written.count(reason) == 1, 'failed rotation tagged in both the console and the report: ' + reason)
        with contextlib.redirect_stdout(io.StringIO()):
            held = {'want': 1500, 'mean': 1200, 'held': False}
            check(perfrun.rotation(d, {'population': held}, {'crowdPose': 0.8}) == 1, 'the same over fewer enemies than asked: no pass')


busy_gate.probe_of = lambda *_: busy_gate.Load   # this machine's own load is not these tests' (tests/busy_gate_test.py)
scenario_files()
log_turnover()
both_plugins()
outlived_runs()
ini_option()
scenarios()
report_parsing()
plugin_work_rows()
probe_parsing()
pacing_note()
hitch_rows()
loadtime_rows()
census_scaling()
perfrun_probe_options()
vanilla_names()
drive_during()
one_run_mission_ready()
rewrite_files()
legs_options()
legs_logs()
wave_ready()
combat_capture()
combat_batch()
legs_run()
flip_run()
flip_unfit()
ab_unfit()
rotation_run()
contention_run()
print(f'{len(failures)} failed' if failures else 'all passed')
sys.exit(1 if failures else 0)
