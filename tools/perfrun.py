"""Measure the game in one go: a scenario in the background, sampled once it is busy, a report, everything put back.

  python tools/perfrun.py SCENARIO [options]
  python tools/perfrun.py LEG LEG... [options]     several scenarios in one launch (legs), e.g.
      python tools/perfrun.py stress:1 stress:10 stress:30 stress:100 M001,key=4d@48,key=esc@53 RM015

SCENARIO
  M001 | RM015 | ROW                 a stock offline mission (tests/autopilot/drive.py's)
  grand                              the test range's grand battle (testrange/gen.py grand_battle)
  horde | blast                      heavier swarms (PRESETS): 400 ants; 300 ants under tank shells, rockets, artillery
  stress:N[:ENEMY]                   swarm times N (the user, 2026-11-07: "a hundred times the monsters and NPCs"):
                                     up to 160*N enemies, 3*N soldier squads (past ~1000 soldiers the plugin's
                                     ai::World capacity patch is what keeps the game up, docs/re/aiworld-re.md),
                                     blast's vehicles shelling them; the PERF OBJECTS rows say how many the game
                                     really held
  swarm[:ENEMY[:PER[:CAP[:LEVEL]]]]  the test range with waves of ENEMY (default giantant01): PER every 2 s while fewer
                                     than CAP live (default 25, 160), at LEVEL (default 0.3, so they live long enough
                                     to pile up), three NPC tanks and three soldier squads fighting them
  bench:E[:S[:ENEMY]]                a pinned population for A/B and scaling (the user, 2026-11-27: stress:N held 2541
                                     enemies one run, 3332 the next): E enemies of ENEMY (default giantant01) on the
                                     range's enemy spots in a fixed order, S soldiers (default BENCH_SOLDIERS = 120,
                                     rounded up to squads of six) by the player, no vehicles. The enemies are mortal
                                     but gen.BENCH_ENEMY_LEVEL (1000) x the stock HP, so none dies in the window
                                     (invincible ones made the plugin's WastedFire skip every target); the soldiers
                                     take no damage from them and come back, the player is invincible, and a refill
                                     loop tops the enemies up to E (a dead one too), so the count stays at E and next
                                     to nothing is spawned in the window. Its warm-up waits for the PERF OBJECTS
                                     enemies to reach E (or stop rising for BENCH_PLATEAU s: the report then says it
                                     fell short), then BENCH_SETTLE s for the fight to close in. Several sizes in one
                                     launch: perfrun.py bench:500 bench:1000 bench:2000 bench:4000; summary.md's
                                     scaling table then gives each phase's ms a step against the enemies and its slope
options
  --dll PATH        EDF6VehicleCrew.dll placed for the run, with the EDF6AutoTurret.dll next to it when there is one
                    (default: this checkout's build; `installed` keeps the game's own)
  --ab A B          two DLLs alternating (--rounds, default 2, so ABAB): frames and CPU only, an A/B table; both
                    with their build's EDF6AutoTurret.dll next to them or neither (refused otherwise: one side would
                    run the game folder's own)
  --warm S          seconds in the mission before sampling (default 45 grand, 30 swarm, 25 a stock mission)
  --cpu S           the clean window (thread CPU, GPU, frame times; nothing suspended), default 20
  --stacks S        the stack window after it, default 20 (0: none)
  --interval MS     stack sampling interval, default 2
  --difficulty N    default 1
  --ini KEY=VALUE   KEY set in EDF6VehicleCrew.ini [VehicleCrew] for the run (repeatable; drive.py --ini), e.g. an A/B
                    of a switch: HavokMultithread=0 against HavokMultithread=1
  --out DIR         default tmp/perf/<scenario>-<time>; refused with files in it
  --presentmon EXE  PresentMon (not shipped: it needs ETW, run perfrun as an administrator) over the clean window:
                    presentmon.csv, the display side (latency-2) in the report
  --cycle N         a load run instead (hitch-5): nothing sampled; the mission left and entered again N times in one
                    launch (drive.py --cycle; --cycle-stay S in each, default 20), each entry's phases and memory points
                    from the plugin log, the first one cold (the launch's first), the rest warm: loads.md
  --key SPEC@S[:MS] hold a key S seconds into the mission for MS (default 300; repeatable; drive.py --key): e.g.
                    4d@50 (M, a virtual-key code in hex) opens the map inside the stack window, so its slow frames'
                    stacks are taken (hitch-3 / hitch-6)
  --shots           a picture of the game window every 15 s (PrintWindow: it costs frames, keep it off to measure)
  --restore         put back what a run could not (the game outlived it): the range mission's files, and every file
                    drive.py placed (the DLLs, the ini) byte for byte with the autopilot removed (drive.py restore)

LEGS (more than one positional argument): one launch, the scenarios one after the other in the given order (the
  user, 2026-11-24: a launch for each set of numbers is slow, and Steam says the game is still running). Each leg: its
  mission entered, its own warm-up (as --warm's default for its scenario), the clean window, the stack window, then
  the next leg: the range mission's files rewritten for it when it is a range scenario (gen.rewrite_scenario: the
  originals kept by the first write stay the ones put back), and the autopilot's `next` command (the mission left
  through the pause menu's withdraw, the result screen skipped, back in through HQMain as at the launch: no memory
  written to skip the game's own way; docs/re/mission-cycle-re.md). A leg is entered when the autopilot logs that its
  mission runs (the loading over: "RUNNING" for the first, "NEXT k entered" for the later ones), its warm-up counted
  from there, and only when the row, the difficulty and the mode's content id it logs are the leg's (a failure
  otherwise); a way in that fails (refused, the pack's mode not entered) ends the run at once, and one not in its
  mission --leg-timeout seconds after it was asked (default 900) ends it there.
  LEG is SCENARIO[,key=SPEC@S[:MS]]...[,warm=S][,diff=N]: keys held S seconds after the leg entered its mission (as
  --key), its own warm-up and difficulty. --key, --ab and --cycle are refused with legs (key= on the leg instead).
  Out: <out>/<leg>/ each (run.json with the leg's windows, cpu.txt, stacks.txt, gpu.csv, its part of the plugin log,
  report.md as a single run's), <out>/summary.md a row a leg; the whole launch's logs in <out>.
  --leg-timeout S   seconds from a leg's `next` until its mission and any enemy wave are ready (default 900: stress:100 leaves at a
                    few frames a second)
  --next-reboot     back in through the script's ReBoot (SystemReset) instead of HQMain
  LEG options for an A/B in one launch (the user, 2026-11-28: 「测试的话想办法快一点，现在每次要测试半天」):
  ini=KEY=VALUE     (repeatable) KEY set in the game's EDF6VehicleCrew.ini for this leg, over the launch's (--ini): the
                    first leg's go into the launch's ini, a later leg's are written before it starts (its `next`, or
                    its stay), and a later leg without ini= has the launch's ini again
  stay              the leg stays in the mission the leg before it is in (no `next`, no loading, no new wave): only its
                    ini written, the plugin reloads it (a hot-reloaded switch: ObjectUpdateMT, NpcParallelThink and
                    the other per-frame ones; a launch-only key changes nothing), STAY_SETTLE s of warm-up (warm=),
                    the clean window, a FLIP_STACKS s stack window (the phases a leg)
  --flip "KEY=VALUE[;KEY=VALUE]"
                    each scenario leg becomes A (as given) then B (these settings), B, A, A, B ... as stay legs
                    (2 x --rounds windows, default ABBA: a drift of the scene over the launch falls on both alike), summary.md's A/B table of the means a phase; --cpu defaults
                    to FLIP_CPU there. HavokMultithread, PreloadMode and LoadTimeProbe re-enter for every sample
                    in the same launch; startup-only switches require separate launches. e.g. perfrun.py bench:2000 bench:4000 --flip "ObjectUpdateMT=0;NpcParallelThink=0"
  --stop "METRIC>=MS"
                    (repeatable) the stop line, written before the run: with --flip, B (the --flip side) saves at least MS
                    standard ms of METRIC over A (A.METRIC>=MS: A over B; below zero: costs at most that much more); without
                    it METRIC<=MS, what the one build costs. METRIC: game step ai pre havok object camera draw render
                    (tools/perf_standard.py). The run ends in one VERDICT: PASS, FAIL or UNCLEAR, from thread CPU time in the
                    machine's standard ms: a busy machine needs no waiting for and no second run. --flip then runs STOP_ROUNDS
                    x 2 short legs without stack windows (switches that re-enter the mission: STOP_REENTRY_ROUNDS x 2)
  --rotate NAME=MS  (repeatable) several optimisations settled in one launch of one scenario: the plugin switches them itself (ini
                    StepAb, src/step_ab.h: one on at a time, each once a round, all off in between) and times whole simulation
                    steps; NAME must save at least MS ms a step (tools/step_ab_report.py ITEMS). --cpu is how long the rotation is
                    watched (default ROTATE_CPU), no stack window. NAME=MS@WINDOW judges the windows it can
                    save in at the speed the others show (tools/step_ab_report.py). units switches wheels and seats together (UnitStats=10).
                    A segment cut into by a pause (--busy-wait) is left out with its
                    pairs, and the watching goes on for as long as the pause took. rotation.md has every item's saving, 95%
                    interval, pairs and 过 / 不过 / 不明确
  --again REASON    measured already (the same DLL, scene and settings: perf-results.jsonl): the kept result is printed and the
                    game not started, unless this says why it must be (the game crashed, the switch did not take ...); the
                    reason is kept with the new result
  --busy-wait S     the most this launch may pause for a machine too busy to measure on (busy_gate.BUSY_WAIT = 600; 0: never paused for,
                    only the first pause ends it). Nothing waits before the launch. While others hold the cores, the GPU or nearly
                    all commit, sampling stops and goes on after it, the game still in its mission: one build's seconds carry on
                    where they stopped, a --flip pair cut into is taken again whole, so A and B always have the same seconds and
                    lie next to each other. The time used up, the run concludes from what it has (too little: UNCLEAR); commit
                    nearly gone, it quits the game at once and does the same (tools/busy_gate.py)
  --normal-priority the game at normal priority (default below normal: tests/autopilot/drive.py BELOW_NORMAL, so the
                    desktop stays usable under a bench of thousands)
  --audible         the game plays its sound (default: silent, tests/autopilot/drive.py; ask the user first)
  --calls 0|1|2     D3D11 calls: off (default), counts or sampled timing. --ini D3DCalls=N wins.
                    Records go to OUT/d3d-calls. Do not compare recorded and unrecorded runs.

What it saves over doing the steps by hand: the range scenarios rewrite only the range mission's four files (gen.
write_scenario) on the installed range, never the full install that regenerates every vehicle and touches Mods; the run
quits as soon as sampling is done instead of staying a fixed time; the report (tools/perf_report.py) is written at the
end. Everything runs under one game lease (tools/gamequeue.py) and the range files, the placed DLLs and the ini are put
back byte for byte: at the run's end, or by --restore when the game outlived the run (drive.py records what it placed
on disk). The game must not be running (it is the user's).
"""
from __future__ import annotations

import collections
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import d3d_calls_collect as records
import gamedir  # noqa: E402
import gamelaunch  # noqa: E402
import gamelease  # noqa: E402
import live_place  # noqa: E402
# a leg's clean window CONTENDED_BUSY busy with others on more than CONTENDED_OTHERS cores is flagged (contention)
from perf_report import CONTENDED_BUSY, CONTENDED_OTHERS  # noqa: E402
import busy_gate  # noqa: E402
import perf_standard  # noqa: E402
import picture_receipts  # noqa: E402
import step_ab_report  # noqa: E402

# bench: soldiers by default (the same S at every E, so the slope is the enemies'); seconds after E is reached before
# sampling (the enemies walking in from 180-450 m); how long a count that stops rising is waited on before sampling it
BENCH_SOLDIERS, BENCH_SETTLE, BENCH_PLATEAU = 120, 30.0, 30.0
STAY_SETTLE = 6.0   # a stay leg's warm-up: the ini reloaded (the next frame) and the old setting's frames out of the rows
FLIP_CPU = 12       # --flip's clean window a leg (four of them a scenario), unless --cpu says
FLIP_STACKS = 8     # a stay leg's stack window: its phases (pre_update ...) for the A/B table, shorter than --stacks
# --stop: many short legs, not few long ones: the pairs' spread is the interval (perf_standard.saving). The PERF STD rows are a
# second long, so the old setting's are out after STOP_SETTLE; no stack windows, their suspended threads are not a cost.
ROTATE_CPU = 600    # --rotate: four items' round is 38 s of steps at 60 a second
STOP_ROUNDS, STOP_REENTRY_ROUNDS, STOP_CPU, STOP_SETTLE = 6, 4, 10, 2.0
BENCH_PINNED = 0.95   # the window's mean enemies under this share of E: the report says the count was not held
WARM = {'grand': 45.0, 'swarm': 30.0, 'horde': 40.0, 'blast': 40.0}   # the waves need this long to fill up; a stock mission's start: 25 s
# (past drive.run's real-mouse nudge at 20 s, which must not fall into the clean window)
SAMPLER = os.path.join(ROOT, 'build', 'rip_sampler.exe')
AUTOPILOT = os.path.join(ROOT, 'build', 'tools', 'EDF6Autopilot.dll')   # tests/autopilot/drive.py installs it
DEFAULT_DLL = os.path.join(ROOT, 'build', 'Mods', 'Plugins', 'EDF6VehicleCrew.dll')


# Heavier range battles (the user, 2026-11-07: "more monsters, and more explosions"): the waves (as swarm's fields)
# and the friends fighting them. horde: 400 ants at once; blast: 300 ants under tank shells, rockets and artillery.
PRESETS = {
    'horde': ('giantant01:40:400:0.3', {'vehicle403_tank_mission': 4}, 4),
    'blast': ('giantant01:40:300:0.3', {'vehicle403_tank_mission': 6, 'edf6tr_katyusha_mission': 2,
                                        'edf6tr_artillery_mission': 2}, 4),
}



def stress_fields(n: int) -> tuple[int, int, float]:
    """stress:N's waves: (per wave, cap, seconds to warm). swarm's cap and squads times N; the waves grow with N so the
    cap can be reached (40 a wave for N up to 5, 400 at most: one wave is one call, a bigger one is a hitch of its own),
    the warm-up as long as filling the cap at that rate takes (2 s a wave), 40 s to 150 s."""
    cap = 160 * n
    per = min(400, 40 * max(1, -(-n // 5)))
    return per, cap, max(40.0, min(150.0, 10.0 + cap / (per / 2.0)))


def plan_for(scenario: str):
    """The range plan of a range scenario, None for a stock mission."""
    import gen
    kind, *rest = scenario.split(':')
    if kind == 'stress':
        n = int(rest[0]) if rest and rest[0] else 1
        if n < 1:
            raise ValueError('stress:N needs N >= 1')
        per, cap, _ = stress_fields(n)
        enemy = rest[1] if len(rest) > 1 and rest[1] else 'giantant01'
        plan = gen.Plan()
        plan.vehicles = {}
        plan.friends = dict(PRESETS['blast'][1])
        plan.squads = 3 * n
        plan.waves = gen.Waves(enabled=True, enemy=enemy, per_wave=per, max_alive=cap, first_delay=3.0, interval=2.0,
                               level=0.3)
        return plan
    if kind == 'bench':
        e = int(rest[0]) if rest and rest[0] else 1000
        soldiers = int(rest[1]) if len(rest) > 1 and rest[1] else BENCH_SOLDIERS
        if e < 1 or soldiers < 0:
            raise ValueError('bench:E[:S[:ENEMY]] needs E >= 1 and S >= 0')
        plan = gen.Plan()
        plan.vehicles = {}
        plan.friends = {}
        plan.scenario = gen.BENCH
        plan.squads = -(-soldiers // 6)
        plan.waves = gen.Waves(enabled=True, enemy=rest[2] if len(rest) > 2 and rest[2] else 'giantant01',
                               per_wave=gen.BENCH_BATCH, max_alive=e, first_delay=3.0, interval=gen.BENCH_GAP,
                               level=gen.BENCH_ENEMY_LEVEL)
        return plan
    if kind == 'grand':
        return gen.grand_battle(gen.Plan())
    if kind in PRESETS:
        # the preset's wave fields, each overridden by one given after it (blast:giantspider01 → spiders)
        rest = [mine if i < len(rest) and rest[i] else theirs for i, (theirs, mine)
                in enumerate(zip(PRESETS[kind][0].split(':'), [*rest, *[''] * 4]))]
    if kind in ('swarm', *PRESETS):
        enemy = rest[0] if len(rest) > 0 and rest[0] else 'giantant01'
        per = int(rest[1]) if len(rest) > 1 else 25
        cap = int(rest[2]) if len(rest) > 2 else 160
        level = float(rest[3]) if len(rest) > 3 else 0.3
        plan = gen.Plan()
        plan.vehicles = {}
        friends, squads = PRESETS[kind][1:] if kind in PRESETS else ({'vehicle403_tank_mission': 3}, 3)
        plan.friends = dict(friends)
        plan.squads = squads
        plan.waves = gen.Waves(enabled=True, enemy=enemy, per_wave=per, max_alive=cap, first_delay=3.0, interval=2.0,
                               level=level)
        return plan
    return None


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def warm_for(scenario: str, override: float | None) -> float:
    """Seconds in the mission before sampling: `override` (--warm, a leg's warm=) or the scenario's own (stress:N its
    stress_fields, the range presets WARM, a stock mission 25)."""
    if override is not None:
        return override
    kind, *rest = scenario.split(':')
    if kind == 'stress':
        return stress_fields(int(rest[0]) if rest and rest[0] else 1)[2]
    if kind == 'bench':   # counted from E reached (population_want), not from the mission's start
        return BENCH_SETTLE
    return WARM.get(kind, 25.0)


def is_range(scenario: str) -> bool:
    """Whether `scenario` runs on the test range (plan_for gives it a plan), not a stock mission."""
    return scenario.split(':')[0] in ('stress', 'grand', 'swarm', 'bench', *PRESETS)


def sample(out: str, warm: float, cpu_s: int, stacks_s: int, interval: int, marks: dict,
           presentmon: str | None = None, *, started: gamelaunch.Game | None,
           busy: busy_gate.Busy | None = None) -> None:
    """The run's `during`: wait `warm`, then the clean window (rip_sampler interval 0 and typeperf side by side), then
    the stack window. A failure is kept in marks['error'] (and ends the stay, as any return does)."""
    try:
        _sample(out, warm, cpu_s, stacks_s, interval, marks, presentmon, started=started, busy=busy)
    except Exception as e:   # noqa: BLE001 - kept for the run's verdict; the run must still quit and restore
        marks['error'] = f'{type(e).__name__}: {e}'


def presentmon_args(exe: str, pid: int, secs: int, csv: str) -> list[str]:
    """PresentMon over the clean window: the game's presents only, v1 columns (perf_report.presentmon_summary)."""
    return [exe, '--process_id', str(pid), '--output_file', csv, '--timed', str(secs), '--terminate_after_timed',
            '--v1_metrics', '--no_console_stats', '--session_name', f'EDF6_{pid}']


machine_times = busy_gate.machine_times


def contention(run: dict, game_cpu_pct: float | None) -> str | None:
    """Why `run`'s clean window was contended (the machine busy, others using cores), None when it was not or is
    not known."""
    m = run.get('machine')
    if not m or not m.get('cores'):
        return None
    busy = m['busy_cores']
    others = busy - (game_cpu_pct or 0) / 100
    if busy < CONTENDED_BUSY * m['cores'] or others <= CONTENDED_OTHERS:
        return None
    return f'contended: the machine {busy:.1f} of {m["cores"]} cores busy, {others:.1f} by other processes'


SPAN_FILES = ('cpu.txt', 'gpu.csv', 'presentmon.csv', 'presentmon-console.log')
SPAN_MIN = 2.0   # a stretch cut shorter than this has no whole second in it


def _sampler_window(note: str) -> list[float] | None:
    """Absolute times inside the sampler, excluding attach and cleanup, even on early exit."""
    match = re.search(r'^window_us (\d+) (\d+)$', note, re.M)
    if match and int(match[2]) >= int(match[1]):
        return [int(v) / 1_000_000 for v in match.groups()]
    return None


def check_sampler() -> None:
    """Refuse before a launch when build/rip_sampler.exe is an older one that does not say what window it covered: the
    whole run would be thrown away at its first window."""
    with tempfile.TemporaryDirectory() as d:
        r = subprocess.run([SAMPLER, str(os.getpid()), '1', '0', os.path.join(d, 'cpu.txt')], capture_output=True, text=True)
    if r.returncode or not _sampler_window(r.stderr):
        raise SystemExit(f'{SAMPLER} is out of date (exit {r.returncode}: {r.stderr.strip()[-200:]}): build the target rip_sampler')


def _span(out: str, pid: int, seconds: int, presentmon: str | None, busy: busy_gate.Busy | None) -> dict:
    """One stretch of the clean window into the folder `out` made for it, at most `seconds` long, less when the machine gets busy: 'wall' what the
    files cover, 'clean' that up to where the load began (None: nothing whole), the machine's cores."""
    stop = os.path.join(out, 'stop')
    pauses = busy.pauses if busy else 0
    # pid_<pid>_ exactly: pid_<pid>* would take in every process whose id starts with the game's
    gpu = subprocess.Popen(['typeperf', rf'\GPU Engine(pid_{pid}_*)\Utilization Percentage', '-si', '1', '-sc',
                            str(seconds), '-f', 'CSV', '-o', os.path.join(out, 'gpu.csv'), '-y'],
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    pm = None
    if presentmon:
        with open(os.path.join(out, 'presentmon-console.log'), 'wb') as diagnostics:
            pm = subprocess.Popen(presentmon_args(presentmon, pid, seconds, os.path.join(out, 'presentmon.csv')),
                                  stdout=diagnostics, stderr=subprocess.STDOUT)
    before = machine_times()
    sampler = subprocess.Popen([SAMPLER, str(pid), str(seconds), '0', os.path.join(out, 'cpu.txt'), stop],
                               stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    cut = None
    while True:
        try:
            _, said = sampler.communicate(timeout=0.25 if busy else None)
            finished = True
        except subprocess.TimeoutExpired:
            finished = False
        # A pause may be confirmed during the final poll, even with no timeout.
        if cut is None and busy and (busy.pauses != pauses or busy.over):
            age = busy.clock() - busy.since if busy.pauses != pauses else 0.0
            cut = time.time() - age
            if not finished:
                with open(stop, 'w', encoding='utf-8'):
                    pass
        if finished:
            break
    after = machine_times()
    wall = _sampler_window(said)
    span: dict = {'wall': wall, 'clean': None, 'cut': cut is not None}
    requested = cut is not None and sampler.returncode == 6 and 'incomplete: stop requested' in said
    if sampler.returncode and not requested:
        span['error'] = f'rip_sampler (CPU window) exit {sampler.returncode}: {said.strip()[-200:]}'
    elif not wall or (not requested and wall[1] <= wall[0]):
        span['error'] = 'rip_sampler (CPU window) missing actual window'
    else:
        span['clean'] = [wall[0], wall[1] if cut is None else min(cut, wall[1])]
    if before and after and after[1] > before[1]:   # the sampler's attach (SymInitialize) in it too: a little long
        cores = os.cpu_count() or 1
        span['machine'] = {'cores': cores, 'busy_cores': round((after[0] - before[0]) / (after[1] - before[1]) * cores, 2)}
    for side in (gpu, pm):
        if side is None:
            continue
        try:
            side.wait(timeout=0 if cut is not None else 15)
        except subprocess.TimeoutExpired:
            side.kill()   # ours, started above
            side.wait()
    if pm is not None and pm.returncode and cut is None:
        span['presentmon'] = f'exit {pm.returncode} (an administrator? ETW)'
    return span


def _sample(out: str, warm: float, cpu_s: int, stacks_s: int, interval: int, marks: dict,
            presentmon: str | None = None, *, started: gamelaunch.Game | None,
            busy: busy_gate.Busy | None = None, pauses: int | None = None) -> None:
    """`busy`: the clean window's clock stands still while the machine is too busy: the window is then several stretches
    (marks['windows']['spans'], cpu_s in all), 'cpu' and the files the longest one, without the seconds the load had begun in. `pauses` (a --flip leg): busy.pauses when its pair
    began; any pause since then, and nothing is kept (marks['voided']), the pair is taken again."""
    made: list[str] = []
    try:
        _sample_spans(out, warm, cpu_s, stacks_s, interval, marks, presentmon, started, busy, pauses, made)
    finally:
        for folder in () if 'target_s' in marks else made:   # a scene step keeps its raw samples
            shutil.rmtree(folder, ignore_errors=True)


def _sample_spans(out: str, warm: float, cpu_s: int, stacks_s: int, interval: int, marks: dict, presentmon: str | None,
                  started: gamelaunch.Game | None, busy: busy_gate.Busy | None, pauses: int | None, made: list[str]) -> None:
    import perf_report
    if not started or not started.alive():
        marks['error'] = 'the launched game is gone'
        return
    pid = started.pid
    os.makedirs(out, exist_ok=True)
    marks['pid'] = pid
    time.sleep(max(0.0, warm))
    whole = pauses is not None
    spans: list[tuple[dict, str]] = []
    left = float(cpu_s)
    while left > 0.5:
        if busy and (busy.over or whole and busy.pauses != pauses or not busy.wait()):
            break
        if not started.alive():
            marks['error'] = 'the launched game exited before CPU sampling'
            break
        folder = tempfile.mkdtemp(prefix=f'span-{len(spans) + 1}-', dir=out)   # made here and now: nothing of an earlier run in it, only this is removed
        made.append(folder)
        span = _span(folder, pid, max(1, math.ceil(left)), presentmon, busy)
        spans.append((span, folder))
        if 'error' in span:
            marks['error'] = span['error']
            break
        clean = span['clean'][1] - span['clean'][0]
        if clean >= SPAN_MIN or not span['cut']:
            left -= clean
        else:
            span['clean'] = None
    voided = whole and busy and busy.pauses != pauses
    good = [s for s in spans if s[0]['clean']]
    if good and not voided:
        best, folder = max(good, key=lambda s: s[0]['clean'][1] - s[0]['clean'][0])
        if best['cut']:
            perf_report.cut_rows(folder, best['wall'][0], best['clean'][1])
        for name in SPAN_FILES:
            if os.path.exists(os.path.join(folder, name)):
                os.replace(os.path.join(folder, name), os.path.join(out, name))
        marks['windows'] = {'cpu': best['clean']}
        if best['cut']:   # rip_sampler's totals cannot be cut: what they are the CPU time of (perf_report.sampled_s)
            marks['windows']['sampled'] = best['wall']
        if len(spans) > 1 or best['cut']:
            marks['windows']['spans'] = [s['clean'] for s, _ in good]
        for key in ('machine', 'presentmon'):
            if key in best:
                marks[key] = best[key]
    if 'target_s' in marks:
        marks['cpu_samples'] = [s for s, _ in spans]
    if 'error' in marks:
        return
    if voided:
        marks['voided'] = True
        return
    if busy and busy.over:
        marks['ended'] = busy.over
        return
    if stacks_s > 0:
        if not started.alive() or 'windows' not in marks:
            marks['error'] = 'no live game or CPU window before stack sampling'
            return
        r = subprocess.run([SAMPLER, str(pid), str(stacks_s), str(interval), os.path.join(out, 'stacks.txt')],
                           capture_output=True, text=True)
        marks['sampler_note'] = r.stderr.strip()[-200:]
        window = _sampler_window(r.stderr)
        if window:
            marks['windows']['stacks'] = window
        if r.returncode:
            marks['error'] = f'rip_sampler (stacks) exit {r.returncode}: {marks["sampler_note"]}'
        elif not window or window[1] <= window[0]:
            marks['error'] = 'rip_sampler (stacks) missing actual window'
        else:
            ran = re.search(r'^ran (\d+) ms$', r.stderr, re.M)
            if not ran or int(ran[1]) < stacks_s * 1000:
                marks['error'] = 'rip_sampler (stacks) incomplete duration'


def busy_for(opts: dict) -> busy_gate.Busy:
    """The launch's pauses. The GPU counts unless every stop line is about the game thread, whose CPU time it does not touch."""
    stops = opts.get('stops') or []
    return busy_gate.Busy(opts.get('busy_wait', busy_gate.BUSY_WAIT), gpu=not stops or any(s.metric == 'render' for s in stops))


def watch_busy(busy: busy_gate.Busy, game: str, gate) -> None:
    """From the mission's start on, its loading too: the machine watched, the game quit as at any run's end when commit runs out."""
    import drive

    started = gate.started
    busy.start(lambda: started.pid if started and started.alive() else None,
               lambda: gate.end(drive.Gate.QUITTING, lambda: drive.quit_game(game, started)))


def busy_ended(busy: busy_gate.Busy, marks: list[dict]) -> None:
    """The legs a pause left without numbers, once it ended the sampling: not failures, their reason said."""
    if busy.over:
        for m in marks:
            if 'windows' not in m or m.get('error', '').startswith(('the run ended', 'RunEnded')):
                m.pop('error', None)
                m['ended'] = busy.over


def plugin_log(game: str) -> str:
    return os.path.join(game, 'Mods', 'Plugins', 'EDF6VehicleCrew.log')


def coop_log(game: str) -> str:
    """EDF6Coop's log (its STATS rows: what the game sent online), next to the plugin's."""
    return os.path.join(game, 'Mods', 'Plugins', 'EDF6Coop.log')


def turret_alongside(dll: str | None) -> str | None:
    """The EDF6AutoTurret.dll `dll`'s build made next to it, None when there is none (or `--dll installed`)."""
    turret = os.path.join(os.path.dirname(dll), 'EDF6AutoTurret.dll') if dll else None
    return turret if turret and os.path.isfile(turret) else None


def placements(dll: str | None) -> tuple[str, ...]:
    """drive.py --place entries for a run: `dll` as EDF6VehicleCrew.dll and, when its build made one next to it, that
    build's EDF6AutoTurret.dll too (one commit's plugins: the game folder's own AutoTurret may be weeks older and its
    cost was charged to the run). None (`--dll installed`): nothing placed."""
    if not dll:
        return ()
    out = [f'{dll}=Plugins/EDF6VehicleCrew.dll']
    turret = turret_alongside(dll)
    if turret:
        out.append(f'{turret}=Plugins/EDF6AutoTurret.dll')
    return tuple(out)


def keep_symbols(dll: str | None, out: str) -> str | None:
    """A copy of `dll` and its PDB in out/symbols, taken before the launch: perf_report names the plugin's frames from
    the PDB of the very build that ran (an exact match), and the build folder is rebuilt after the run. The copy's path,
    None without a dll or a PDB next to it."""
    if not dll or not os.path.isfile(dll):
        return None
    pdb = os.path.splitext(dll)[0] + '.pdb'
    if not os.path.isfile(pdb):
        return None
    keep = os.path.join(out, 'symbols')
    os.makedirs(keep, exist_ok=True)
    for f in (dll, pdb):
        shutil.copy2(f, os.path.join(keep, os.path.basename(f)))
    return os.path.join(keep, os.path.basename(dll))


def loaded_plugins(game: str, dll: str | None) -> dict:
    """What the game loads in a run with `dll`, taken before the launch (as placements places them): each plugin's
    file, where it comes from and its sha256. AutoTurret: the build's own next to `dll` (built-alongside), else the game
    folder's (game-folder), else none (sha256 None)."""
    plugins = os.path.join(game, 'Mods', 'Plugins')
    crew = dll or os.path.join(plugins, 'EDF6VehicleCrew.dll')
    turret = turret_alongside(dll)
    source = 'built-alongside'
    if not turret:
        turret, source = os.path.join(plugins, 'EDF6AutoTurret.dll'), 'game-folder'
        if not os.path.isfile(turret):
            turret, source = None, 'none'
    return dict(dll_used=crew, sha256=sha256(crew) if os.path.isfile(crew) else None,
                turret=turret, turret_source=source, turret_sha256=sha256(turret) if turret else None)


def ab_turrets(game: str, a: str, b: str) -> str | None:
    """Why an A/B of `a` and `b` would not compare the VehicleCrew builds alone (None: it would): one side with its
    build's AutoTurret, the other with the game folder's."""
    sa, sb = (loaded_plugins(game, d)['turret_source'] for d in (a, b))
    if (sa == 'built-alongside') != (sb == 'built-alongside'):
        return (f'--ab: A runs AutoTurret from {sa}, B from {sb}: put the same build\'s EDF6AutoTurret.dll next to both '
                'DLLs, or next to neither')
    return None


def log_mark(log: str) -> tuple[int, int]:
    """The plugin log's file id and size before a launch ((0, 0): none yet)."""
    try:
        st = os.stat(log)
    except OSError:
        return (0, 0)
    return (st.st_ino, st.st_size)


def run_log(log: str, mark: tuple[int, int]) -> bytes | None:
    """Read from the marked file id through up to two rotations, oldest first."""
    if not os.path.exists(log):
        return None
    ino, size = mark
    parts: list[bytes] = []
    for suffix in ('', '.1', '.2'):
        try:
            with open(log + suffix, 'rb') as f:
                hit = ino and os.fstat(f.fileno()).st_ino == ino
                if hit:
                    f.seek(size)
                parts.append(f.read())
                if hit or (not ino and not parts[-1].startswith(b'(log continued:')):
                    break
        except FileNotFoundError:
            if not ino:
                break
    else:
        parts.append(b'(perfrun: the log turned over more than once; its start is lost)\r\n')
    return b''.join(reversed(parts))


# With the panel on, use a live half-second count instead of waiting up to five seconds
# for PERF OBJECTS. Ignore menu frames. The long-window census still verifies the run.
WAVE_OBJECTS = re.compile(rb'(?m)^\[[^\]\r\n]+\] (?:PERF OBJECTS enemies |'
                          rb'PERFCOMBAT frames=\d+ steps=[1-9]\d* ms=[\d.]+ worst=[\d.]+ enemies=)(-?\d+)(?=[, ])')


def needs_population(plan, opts: dict) -> bool:
    """Only scenarios which expect waves and have object telemetry can use the population milestone."""
    debug = '1'
    for setting in opts['ini']:
        key, _, value = setting.partition('=')
        if key.strip().lower() == 'debug':
            debug = value.strip().lower()
    return bool(plan and plan.waves.enabled and plan.waves.per_wave > 0 and debug not in ('0', 'false', 'off', 'no'))


def population_want(plan) -> int:
    """The live enemies wait_population waits for: bench's E (its warm-up counts from there), any other wave's first."""
    import gen
    return int(plan.waves.max_alive) if plan is not None and plan.scenario == gen.BENCH else 1


def population_ready(counts: list[tuple[float, int]], want: int, now: float, plateau: float = BENCH_PLATEAU) -> bool:
    """Given the PERF OBJECTS enemies seen so far ((time, count), oldest first): `want` reached, or (want > 1) live
    enemies whose count has not risen for `plateau` s (the game holds no more: sampled anyway, the report says so)."""
    if any(n >= want for _, n in counts):
        return True
    if want <= 1 or not counts or max(n for _, n in counts) <= 0:
        return False
    top = max(n for _, n in counts)
    first_top = next(t for t, n in counts if n == top)
    return now - first_top >= plateau


def wait_population(game: str, log: str, timeout: float, gate=None, want: int = 1) -> str | None:
    """The mission entry can precede actor creation by tens of seconds. Use only object counts appended after it:
    until `want` enemies live (population_ready)."""
    import drive
    mark = log_mark(log)
    deadline = time.monotonic() + timeout
    seen: dict[int, float] = {}   # a row's offset in the log: when it was first read
    while time.monotonic() < deadline:
        if gate is not None and gate.state != drive.Gate.OPEN:
            return 'the run ended before the enemy wave became active'
        if not drive.game_pids():
            return 'the game exited before the enemy wave became active'
        try:
            current = run_log(log, mark) or b''
        except OSError:
            current = b''   # the logger may be rotating the file
        now = time.monotonic()
        counts = [(seen.setdefault(row.start(), now), int(row[1])) for row in WAVE_OBJECTS.finditer(current)]
        if population_ready(counts, want, now):
            return None
        time.sleep(0.5)
    return 'no live enemy wave before the readiness deadline (--leg-timeout)'


# Changing these requires a new physics world or a new mission load. Re-enter for A and B alike.
# CoarseFor selects a shape at construction. A hot change cannot replace bodies in flight.
REENTRY = {'LoadTimeProbe', 'PreloadMode', 'HavokMultithread', 'AirframeCoarseShape'}
# FIXED is read once in a launch, the device's or a hook's making: a new value in the ini is loaded and changes nothing (or, installed off,
# cannot come on). Do not exclude a live option just because its hook has to be installed at startup.
FIXED = {'LivePerf', 'Debug', 'PerfProbe', 'D3DCalls', 'FrameRateFlip', 'MaxFrameLatency', 'ShaderCacheKeyFix', 'TexturePool',
         'StepAb', 'SceneWorkers', 'PerfPreferCores', 'PictureSplit', 'SnapshotProbe',
         'Enabled', 'TestRangeContent', 'EDF41Content', 'EDF5CampaignContent', 'VehicleWelding', 'BigWorld', 'TerrainShare',
         'Edf41Sound', 'Edf41Ai', 'Edf41Mother', 'Edf41Mother401', 'Edf41Robo'}


def switch_names(settings: list[str]) -> set[str]:
    return {s.partition('=')[0].strip().lower() for s in settings}


def wait_ready(log: str, mark: tuple[int, int], gate, timeout: float) -> str | None:
    """MissionMgr can say RUNNING before the player preload ends. Wait for its first world frame."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and gate.state == gate.OPEN:
        if b'] LIVEPERF ready' in (run_log(log, mark) or b''):
            return None
        time.sleep(.25)
    return 'no first world frame after preload (LIVEPERF ready)'


def wait_havok(log: str, mark: tuple[int, int], enabled: str, gate) -> str | None:
    """The last reset and (when enabled) a successful attachment after that reset, never the previous pool."""
    deadline = time.monotonic() + RELOAD_TIMEOUT
    while time.monotonic() < deadline and gate.state == gate.OPEN:
        _, reset, tail = (run_log(log, mark) or b'').rpartition(b'HAVOKMT reset: requested=')
        if reset and tail.startswith((enabled.encode() + b'\r', enabled.encode() + b'\n')):
            if enabled == '0' or re.search(rb'HAVOKMT [1-9]\d* worker threads process', tail):
                return None
        time.sleep(.2)
    return 'no fresh physics reset confirming HavokMultithread=' + enabled


RELOADED = re.compile(rb'\] CONFIG reloaded')
RELOAD_TIMEOUT = 15.0   # the plugin looks at the ini's write time once a second, once a frame (a bench's 3 a second)


def wait_reload(log: str, mark: tuple[int, int], timeout: float, gate=None) -> str | None:
    """A stay leg's ini written: until the plugin logs that it reloaded it (src/plugin.cpp ReloadConfigIfChanged)
    after `mark`; why not, when it does not within `timeout` s (the leg's windows would be the leg before's)."""
    import drive
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if gate is not None and gate.state != drive.Gate.OPEN:
            return 'the run ended before the plugin reloaded the ini'
        try:
            if RELOADED.search(run_log(log, mark) or b''):
                return None
        except OSError:
            pass   # the logger may be rotating the file
        time.sleep(0.25)
    return f'the plugin did not reload the ini within {timeout:.0f} s (no CONFIG reloaded row): the leg would be the last one'


def check_wave_window(plan, opts: dict, marks: dict, log: str, *, modes=None, timeline=None) -> None:
    """A successful spawn or installation before warm-up is insufficient if the sample changed underneath."""
    window = marks.get('windows', {}).get('cpu')
    if window:
        if modes is None and picture_receipts.requested(opts.get('ini', ())):
            modes, = picture_receipts.profiles(opts['ini'], [()])
        if modes:
            (timeline or picture_receipts.Timeline.read(log)).attach(modes, marks)
    if spans := marks.get('windows', {}).get('spans'):   # paused in between: the battle went on all through it
        window = [spans[0][0], spans[-1][1]]
    if window and plan and not marks.get('error') and os.path.isfile(log):
        with open(log, 'rb') as rows:
            if any(b'STREAMWORLD map AF_STREAM_RANGE:' in row and b'not streamed' in row for row in rows):
                marks['error'] = 'range terrain did not load; check the installed STREAM and plugin versions'
                return
    if window and not marks.get('error') and os.path.isfile(log):
        # A player who fell through the ground looks at nothing for the rest of the run: cheap frames, no result.
        import perf_report
        fell = perf_report.player_fall(log, window[1])
        if fell:
            marks['error'] = f'the player fell through the ground before the measurement ended: {fell}'
            return
    if window and not marks.get('error') and needs_population(plan, opts):
        import perf_report
        objects = perf_report.read_objects(log, tuple(window))
        if not objects:
            marks['error'] = 'no object counts in the battle measurement window'
        elif objects['enemies'][1] <= 0:
            marks['error'] = 'no live enemies in the battle measurement window'
        elif population_want(plan) > 1:   # bench: the count it was to hold, and what the window held
            want = population_want(plan)
            marks['population'] = {'want': want, 'mean': objects['enemies'][0], 'max': objects['enemies'][1],
                                   'held': objects['enemies'][0] >= BENCH_PINNED * want}


def launch_settings(opts: dict) -> tuple[tuple[str, ...], int]:
    """What a launch puts over the game's own ini, in order, the later of two for one key winning; and the D3DCalls mode it runs with, read
    once: with a run of legs the first one's ini= is in the file by then. The kept results' keys are made of these (store_keys)."""
    legs = opts.get('legs') or []
    settings = ('Debug=1', 'PerfProbe=1', *(('LivePerf=1',) if len(legs) > 1 else ()), *opts['ini'])
    return settings, records.mode_of(opts['calls'], (*settings, *(legs[0]['ini'] if len(legs) > 1 else ())))


def one_run(game: str, scenario: str, out: str, dll: str | None, opts: dict, variant: str = '') -> int:
    """One launch of the game: the scenario, sampled, its run.json and logs in `out`; everything put back. Non-zero
    when nothing was sampled, the run failed, or the range's files could not be put back (the game still running)."""
    import drive
    import gen
    if drive.game_pids():
        raise SystemExit('the game is running (the user may be playing): not touched')
    os.makedirs(out, exist_ok=True)
    plan = plan_for(scenario)
    warm = warm_for(scenario, opts['warm'])
    settings, mode = launch_settings(opts)
    modes = {}
    if not opts.get('cycle') and picture_receipts.requested(settings):
        modes, = picture_receipts.profiles(settings, [()], drive.ini_with(game, settings))
    marks: dict = {'d3dCalls': mode}
    log = plugin_log(game)
    # the plugin appends to its log across launches: only what this launch writes is this run's
    log_at = log_mark(log)
    clog = coop_log(game)
    clog_at = log_mark(clog)
    cycle = opts.get('cycle')
    wait_for_wave = not cycle and needs_population(plan, opts)
    gate = drive.Gate()
    mission = 'range' if plan else scenario

    busy = busy_for(opts)

    def during() -> None:
        began = time.monotonic()
        watch_busy(busy, game, gate)
        why = wait_next(game, 0, 0, opts['leg_timeout'], mission, opts['difficulty'], gate)
        if why:
            marks['error'] = why
            return
        marks['entered'] = time.time()
        if opts.get('keys'):
            threading.Thread(target=hold_leg_keys, args=(game, opts['keys'], marks['entered'], marks, gate),
                             daemon=True).start()
        if wait_for_wave:
            remaining = opts['leg_timeout'] - (time.monotonic() - began)
            why = wait_population(game, log, remaining, gate, population_want(plan))
            if why:
                marks['error'] = why
                return
            marks['population_ready'] = time.time()
        sample(out, warm, opts['cpu'], opts['stacks'], opts['interval'], marks, opts.get('presentmon'),
               started=gate.started, busy=busy)

    loaded = loaded_plugins(game, dll)   # before the launch: the files the game is about to load
    kept = keep_symbols(dll, out)
    skipped = gen.write_scenario(game, plan) if plan else []
    rc = 1
    try:
        place = placements(dll)
        stay = opts.get('cycle_stay', 20.0)
        # a load run: each entry its stay and a load (two minutes at most, a big map cold), then CYCLE done
        longest = int(cycle * (stay + 120) + 60) if cycle else int(warm + opts['cpu'] + opts['stacks'] + 90)
        if not cycle:
            longest += math.ceil(opts['leg_timeout'] + busy.limit)
        # Debug=1 is the shipped default (EDF6VehicleCrew.ini): the PERF rows, and what players run; PerfProbe=1 the
        # frame split, the render thread and the channels (src/perf_probe.h)
        rc = drive.run(game, mission, opts['difficulty'], longest,
                       os.path.join(out, 'autopilot.log'), place=place, ini=settings,
                       calls=mode, calls_out=os.path.join(out, 'd3d-calls'),
                       shots=os.path.join(out, 'shots') if opts['shots'] else None,
                       extra=() if cycle else ('running',), keys=tuple(opts.get('keys', ())) if cycle else (),
                       during=None if cycle else during, gate=gate,
                       quit_wait=600,   # stress:100 at 8 fps was still leaving the mission after drive's 90 s
                       cycle=(cycle, stay, False) if cycle else None, audible=opts['audible'])
    finally:
        busy.stop()
        # What drive.run left is on disk (drive.placed_dir), not in which way its own look at the game went: the game
        # closed by now, it is put back here (restore_placed does nothing when drive.run already did).
        if drive.game_pids():
            if plan or drive.anything_left(game):
                print('!!! the game is still running: NOT put back: the placed plugins, the ini, the autopilot' +
                      (f', the range mission (its originals kept in {gen.scenario_backup(game)})' if plan else '') +
                      '. python tools/perfrun.py --restore once the game is closed')
                rc = rc or 1
        else:
            if plan:
                gen.restore_scenario(game)
            if not drive.restore_placed(game):
                print('!!! not everything placed is put back (said above): python tools/perfrun.py --restore '
                      'once it is dealt with')
                rc = rc or 1
    data = run_log(log, log_at)
    if data is not None:
        with open(os.path.join(out, 'vehiclecrew.log'), 'wb') as f:
            f.write(data)
    data = run_log(clog, clog_at)   # only with EDF6Coop installed
    if data:
        with open(os.path.join(out, 'coop.log'), 'wb') as f:
            f.write(data)
    marks = dict(marks)   # a snapshot: the sampling thread may still run when the game ended first
    busy_ended(busy, [marks])
    if not cycle:
        check_wave_window(plan, opts, marks, os.path.join(out, 'vehiclecrew.log'), modes=modes)
    run = dict(scenario=scenario, variant=variant, dll=kept or dll, built=dll, **loaded,
               warm=warm, edf_dll=os.path.join(game, 'EDF.dll'), drive_rc=rc, skipped=skipped, cycle=cycle, busy=busy.summary(),
               **marks)
    with open(os.path.join(out, 'run.json'), 'w', encoding='utf-8') as f:
        json.dump(run, f, indent=1)
    if cycle:
        return rc
    if marks.get('error') or 'windows' not in marks:
        print('sampling failed:', marks.get('error') or marks.get('ended') or f'drive.py ended first (rc {rc})')
        return rc if marks.get('ended') and not marks.get('error') else 1
    if why := perf_standard.unfit(marks):
        print('invalid sample:', why)
        return rc or 1
    return rc


def seconds(text: str, positive: bool = False) -> float:
    """A number of seconds from the command line: finite, not negative (above 0 with `positive`); ValueError
    otherwise (float() takes nan, inf and -5 as well)."""
    v = float(text)
    if not math.isfinite(v) or v < 0 or (positive and v == 0):
        raise ValueError(text)
    return v


def leg_option(text: str) -> dict:
    """One positional argument: SCENARIO[,key=SPEC@S[:MS]]...[,warm=S][,diff=N][,ini=KEY=VALUE]...[,stay] (MS default
    300, as --key's)."""
    scenario, *parts = text.split(',')
    if not scenario:
        raise SystemExit(f'{text}: no scenario before its leg options')
    leg: dict = {'scenario': scenario, 'keys': [], 'warm': None, 'difficulty': None, 'ini': [], 'stay': False}
    for part in parts:
        if part == 'stay':
            leg['stay'] = True
            continue
        name, eq, value = part.partition('=')
        if not eq or not value:
            raise SystemExit(f'{text}: a leg option is NAME=VALUE (key=, warm=, diff=, ini=) or stay, not "{part}"')
        try:
            if name == 'ini':
                if '=' not in value:
                    raise ValueError(value)
                leg['ini'].append(value)
            elif name == 'key':
                import drive
                leg['keys'].append(drive.key_option(value if ':' in value else value + ':300'))
            elif name == 'warm':
                leg['warm'] = seconds(value)
            elif name == 'diff':
                leg['difficulty'] = int(value)
                if not 0 <= leg['difficulty'] <= 4:
                    raise ValueError(value)
            else:
                raise SystemExit(f'{text}: unknown leg option {name} (key=, warm=, diff=, ini=, stay)')
        except ValueError:
            raise SystemExit(f'{text}: bad {name}={value}') from None
    return leg


def leg_names(legs: list[dict]) -> list[str]:
    """Each leg's folder under the run's: the scenario (':' as '_'), -2, -3 ... on one run twice."""
    names: list[str] = []
    for leg in legs:
        base = leg.get('name') or leg['scenario'].replace(':', '_')
        name, k = base, 1
        while name in names:
            k += 1
            name = f'{base}-{k}'
        names.append(name)
    return names


def leg_mission(scenario: str) -> str:
    """The `mission` / `next` name of a leg: range for a range scenario, the stock mission itself otherwise."""
    return 'range' if is_range(scenario) else scenario


def legs_longest(warms: list[float], cpu_s: int, stacks_s: int, leg_timeout: float) -> int:
    """drive.run's SECONDS for a launch of legs (counted from the first mission's PlayMission_Offline, its loading
    still ahead): every leg's sampling, every leg's way in (the first one's loading too) at its longest, and 90 s (as
    one_run's): only the deadline, the run quits as soon as the last leg is sampled."""
    return int(sum(w + cpu_s + stacks_s for w in warms) + len(warms) * leg_timeout + 90)


TIME = re.compile(rb'^\[(?:\d{4}-\d\d-\d\d )?(\d+):(\d+):(\d+(?:\.\d+)?)\]')


def tod(t: float) -> float:
    """Wall-clock `t` as the time of day the logs stamp their rows with (local time)."""
    lt = time.localtime(t)
    return lt.tm_hour * 3600 + lt.tm_min * 60 + lt.tm_sec + (t % 1)


def split_log(data: bytes, start: float, bounds: list[float]) -> list[bytes]:
    """One launch's log (rows stamped [HH:MM:SS.sss], EDF6Coop's with the date first) cut at the wall-clock `bounds`
    (ascending: each later leg's `next` handed): len(bounds) + 1 pieces, a leg's leaving and loading in its own piece.
    A row's time is counted from `start` (taken before the launch), so a run past midnight still cuts right (a run is
    under a day; a stamp a little before `start` is clock slop, at `start`); a row without a stamp (a dump's
    continuation) goes with the row before it."""
    base = tod(start)
    pieces: list[list[bytes]] = [[] for _ in range(len(bounds) + 1)]
    k = 0
    for line in data.splitlines(keepends=True):
        m = TIME.match(line)
        if m:
            d = (int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]) - base) % 86400
            t = start + (0.0 if d > 86400 - 3600 else d)
            k = sum(1 for b in bounds if b <= t)
        pieces[k].append(line)
    return [b''.join(p) for p in pieces]


def hold_leg_keys(game: str, keys: list[tuple[str, float, int]], entered: float, marks: dict, gate) -> None:
    """A leg's key= holds, each S seconds after the leg entered its mission (drive.key: the autopilot's keys file,
    through the run's gate: none once its end began)."""
    import drive
    for spec, at, ms in sorted(keys, key=lambda k: k[1]):
        time.sleep(max(0.0, entered + at - time.time()))
        try:
            drive.key(game, spec, ms, gate)
        except Exception as e:   # noqa: BLE001 - kept for the leg's run.json; the leg's sampling goes on
            marks['key_error'] = f'{spec}@{at:g}: {type(e).__name__}: {e}'
            return
        marks.setdefault('keys_held', []).append([spec, at, ms, round(time.time() - entered - ms / 1000, 1)])


def wait_next(game: str, k: int, seen: int, timeout: float, mission: str, difficulty: int,
              gate=None) -> str | None:
    """Until the launch's k-th mission entry (k 0: the first, its RUNNING row; k 1...: the k-th `next`) runs the
    mission asked (None) or why not: the way in failed (refused, the pack's mode not entered, the script back at the
    title: at once, not after `timeout`), the mission running is another one (its row, difficulty or mode's content id
    not `mission`'s / `difficulty`), the game gone, the run's end begun, or `timeout` seconds passed. The autopilot log
    rows after the first `seen` (those before the ask) are read."""
    import drive
    what = f'next {k}' if k else 'the first mission'
    end = time.time() + timeout
    while time.time() < end:
        how = drive.entry_outcome(drive.rows(game)[seen:], k)
        if how and how[0] == 'failed':
            return f'{what} failed: {how[1]}'
        if how:
            row, content = drive.mission_target(game, mission)
            bad = drive.entry_mismatch(how[1], row, difficulty, content)
            return f'{what} entered another mission than {mission} (difficulty {difficulty}): {bad}' if bad else None
        if not drive.game_pids():
            return f'the game exited before {what} was in its mission'
        if gate is not None and gate.state != drive.Gate.OPEN:
            return f'the run ended before {what} was in its mission'
        time.sleep(0.5)
    return f'{what} not in its mission {timeout:.0f} s after it was asked (--leg-timeout)'


def run_legs(game: str, legs: list[dict], plans: list, warms: list[float], difficulties: list[int], dirs: list[str],
             legmarks: list[dict], skipped: list, state: dict, opts: dict) -> None:
    """drive.run's `during` for legs: the first leg is in its mission when this starts; each leg sampled into its
    folder (its keys on a thread of their own), then the next one's range files and its `next`. The first failure ends
    the run (kept in its leg's marks['error']; returning ends drive.run's stay)."""
    import drive
    import gen
    gate = state['gate']
    busy = state['busy']
    watch_busy(busy, game, gate)
    i = 0
    entry = -1   # the launch's mission entries so far (0: the first; a stay leg makes none)
    todo = collections.deque(range(len(legs)))   # a pair a pause cut into comes back to its front
    in_place = set()   # legs taken again in the mission they entered
    ini_now: list[str] = []   # the leg's ini= the game runs with
    fought = 0.0   # when the mission's battle was there
    pair = {}   # --flip: the pair under way: its first leg, busy.pauses and the clock when it began

    def again(marks: dict) -> bool:
        """After a leg of an A/B: whether a pause voided it. Both legs of a pair then come back when they share a mission: a battle grows
        in the minutes between them, and that must not be charged to one side."""
        if not marks.pop('voided', None):
            return False
        busy.void(busy.since - pair['clock'])
        for k in range(pair['first'], i + 1):
            legmarks[k].clear()
        if not legs[pair['first']]['stay'] and pair['first'] + 1 < len(legs) and legs[pair['first'] + 1]['stay']:
            in_place.add(pair['first'])
        todo.extendleft(range(i, pair['first'] - 1, -1))
        return True

    try:
        while todo:
            i = todo.popleft()
            leg = legs[i]
            stay = leg['stay'] or i in in_place
            whole = {}
            if opts.get('flip'):
                if i % 2 == 0 or not leg['stay']:   # a pair (flip_legs: legs 0 1, 2 3, ..); re-entered legs each start the battle anew
                    if entry >= 0 and not busy.wait():   # (a mission is not loaded into a full machine either)
                        return
                    pair = {'first': i, 'pauses': busy.pauses, 'clock': busy.clock()}
                whole = {'pauses': pair['pauses']}
            began = time.monotonic()
            marks = legmarks[i]
            mission = leg_mission(leg['scenario'])
            seen = 0   # the first: every row of the launch (its `running` went with the mission)
            if stay:   # the mission the leg before is in: its ini only, reloaded by the plugin
                mark = log_mark(plugin_log(game))
                with gate.writing():
                    drive.replace_placed(game, INI_DEST, drive.edit_ini(state['ini'], tuple(leg['ini'])))
                marks['asked'] = time.time()
                why = wait_reload(plugin_log(game), mark, RELOAD_TIMEOUT, gate)
                if why:
                    marks['error'] = why
                    return
                marks['entered'] = time.time()
                ini_now = leg['ini']
                _sample(dirs[i], warms[i] if leg['stay'] else max(state['settle'], warms[i] - (time.time() - fought)), opts['cpu'],
                        0 if opts.get('stops') else FLIP_STACKS if leg['stay'] else opts['stacks'], opts['interval'], marks,
                        opts.get('presentmon'), started=gate.started, busy=busy, **whole)
                if again(marks):
                    continue
                if busy.over:
                    return
                if marks.get('error') or 'windows' not in marks:
                    marks.setdefault('error', 'not sampled')
                    return
                marks['done'] = time.time()
                continue
            entry += 1
            reset_mark = log_mark(plugin_log(game)) if entry else state['launch_mark']
            if entry:
                if leg['ini'] or ini_now:   # this leg's settings (or the launch's again) before its way in
                    payload = drive.edit_ini(state['ini'], tuple(leg['ini']))
                    with gate.writing():
                        drive.replace_placed(game, INI_DEST, payload)
                    if opts.get('flip'):
                        why = wait_reload(plugin_log(game), reset_mark, RELOAD_TIMEOUT, gate)
                        if why:
                            marks['error'] = why
                            return
                seen = len(drive.rows(game))
                # the range's files and the `next`, each checked and written under the run's gate: nothing after the
                # run's quit (it would overwrite it) or once it puts things back (left behind) -- drive.Gate
                if plans[i]:
                    with gate.writing():
                        skipped[i] = (gen.rewrite_scenario if state['written'] else gen.write_scenario)(game, plans[i])
                        state['written'] = True
                marks['asked'] = time.time()
                drive.command(game, drive.next_command(mission, difficulties[i], opts['next_reboot']), gate)
            # in its mission once the mission runs (the loading over), every leg the same way: its warm-up from there
            why = wait_next(game, entry, seen, opts['leg_timeout'], mission, difficulties[i], gate)
            ini_now = leg['ini']
            if not why and not entry:
                state['live'] = b'] LIVEPERF armed' in (run_log(plugin_log(game), state['launch_mark']) or b'')
            if not why and state.get('live'):
                why = wait_ready(plugin_log(game), reset_mark, gate,
                                 opts['leg_timeout'] - (time.monotonic() - began))
            if not why and 'havokmultithread' in switch_names(opts.get('flip') or []):
                import support_config
                wanted = support_config.get(drive.ini_with(game, ()).decode('utf-8-sig'), 'HavokMultithread') or '1'
                why = wait_havok(plugin_log(game), reset_mark, wanted, gate)
            if why:
                marks['error'] = why
                return
            marks['entered'] = time.time()
            keys = threading.Thread(target=hold_leg_keys, args=(game, leg['keys'], marks['entered'], marks, gate),
                                    daemon=True)
            keys.start()
            if needs_population(plans[i], opts):
                why = wait_population(game, plugin_log(game), opts['leg_timeout'] - (time.monotonic() - began), gate,
                                      population_want(plans[i]))
                if why:
                    marks['error'] = why
                    return
                marks['population_ready'] = time.time()
            fought = time.time()
            if whole:   # the pair begins with the battle, not with its loading
                if not busy.wait():
                    return
                pair.update(pauses=busy.pauses, clock=busy.clock())
                whole = {'pauses': busy.pauses}
            _sample(dirs[i], warms[i], opts['cpu'], 0 if opts.get('flip') and opts.get('stops') else opts['stacks'],
                    opts['interval'], marks, opts.get('presentmon'), started=gate.started, busy=busy, **whole)
            keys.join()
            if again(marks):
                continue
            if busy.over:
                return
            if marks.get('error') or 'windows' not in marks:
                marks.setdefault('error', 'not sampled')
                return
            marks['done'] = time.time()
    except Exception as e:   # noqa: BLE001 - kept for the run's verdict; the run must still quit and restore
        legmarks[i]['error'] = f'{type(e).__name__}: {e}'


INI_DEST = 'Plugins/EDF6VehicleCrew.ini'   # drive.run's --ini placement, rewritten for a leg's ini=


def multi_run(game: str, legs: list[dict], out: str, dll: str | None, opts: dict) -> int:
    """One launch of the game for all `legs` in order: each leg's run.json, logs and samples in <out>/<leg>/, the
    launch's whole logs in `out`; everything put back once, at the end. Non-zero when a leg was not sampled, the run
    failed, or not everything could be put back."""
    import drive
    import gen
    if drive.game_pids():
        raise SystemExit('the game is running (the user may be playing): not touched')
    plans = [plan_for(leg['scenario']) for leg in legs]
    if any(plans):
        if gen.installed(game) and os.path.exists(gen.scenario_backup(game)):
            raise SystemExit(f'上一次的测试场原件还留在 {gen.scenario_backup(game)}：先 python tools/perfrun.py --restore')
        for plan in plans:   # every range leg's checks before the launch, not found out half way through it
            if plan:
                gen.check_scenario(game, plan)
    names = leg_names(legs)
    dirs = [os.path.join(out, n) for n in names]
    for d in dirs:
        os.makedirs(d, exist_ok=True)
    settle = STOP_SETTLE if opts.get('stops') else STAY_SETTLE
    warms = [(leg['warm'] if leg['warm'] is not None else settle) if leg['stay'] else
             warm_for(leg['scenario'], leg['warm'] if leg['warm'] is not None else opts['warm']) for leg in legs]
    difficulties = [leg['difficulty'] if leg['difficulty'] is not None else opts['difficulty'] for leg in legs]
    skipped: list = [[] for _ in legs]
    launch_ini, mode = launch_settings({**opts, 'legs': legs})
    initial_ini = (*launch_ini, *legs[0]['ini'])
    legmarks: list[dict] = [{'d3dCalls': mode} for _ in legs]
    # the launch's ini (before drive.run places it, from the game's own): a later leg's ini= go over it
    state = {'gate': drive.Gate(), 'written': False, 'ini': drive.ini_with(game, records.with_mode(launch_ini, mode)), 'busy': busy_for(opts), 'settle': settle}
    if 'frameratecap' in switch_names(opts.get('flip') or []):
        import support_config
        initial = drive.edit_ini(state['ini'], tuple(legs[0]['ini']))
        cap = int(support_config.get(initial.decode('utf-8-sig'), 'FrameRateCap') or '170')
        if cap not in (-1, 1) and cap < 61:
            raise SystemExit('FrameRateCap=0 at launch installs no frame gate: start with --ini FrameRateCap=170')
    log = plugin_log(game)
    log_at = log_mark(log)
    clog = coop_log(game)
    clog_at = log_mark(clog)
    state['launch_mark'] = log_at
    loaded = loaded_plugins(game, dll)
    kept = keep_symbols(dll, out)
    start = time.time()
    if plans[0]:
        skipped[0] = gen.write_scenario(game, plans[0])
        state['written'] = True
    rc = 1
    try:
        rc = drive.run(game, leg_mission(legs[0]['scenario']), difficulties[0],
                       legs_longest(warms, opts['cpu'], opts['stacks'], opts['leg_timeout']) + math.ceil(state['busy'].limit),
                       os.path.join(out, 'autopilot.log'), place=placements(dll),
                       ini=initial_ini, calls=opts['calls'], calls_out=os.path.join(out, 'd3d-calls'),
                       shots=os.path.join(out, 'shots') if opts['shots'] else None,
                       during=lambda: run_legs(game, legs, plans, warms, difficulties, dirs, legmarks, skipped, state,
                                               opts),
                       quit_wait=600, extra=('running',), gate=state['gate'], audible=opts['audible'])
    finally:
        state['busy'].stop()
        state['gate'].end(drive.Gate.CLOSED)   # drive.run did already, unless it never got that far
        if drive.game_pids():
            if state['written'] or drive.anything_left(game):
                print('!!! the game is still running: NOT put back: the placed plugins, the ini, the autopilot' +
                      (f', the range mission (its originals kept in {gen.scenario_backup(game)})'
                       if state['written'] else '') + '. python tools/perfrun.py --restore once the game is closed')
                rc = rc or 1
        else:
            if state['written']:
                gen.restore_scenario(game)
            if not drive.restore_placed(game):
                print('!!! not everything placed is put back (said above): python tools/perfrun.py --restore '
                      'once it is dealt with')
                rc = rc or 1
    legmarks = [dict(m) for m in legmarks]   # snapshots: the legs' thread may still run when the game ended first
    busy_ended(state['busy'], legmarks)
    reached = [m['asked'] for m in legmarks[1:] if 'asked' in m]
    for path, at, name in ((log, log_at, 'vehiclecrew.log'), (clog, clog_at, 'coop.log')):
        data = run_log(path, at)
        if not data:
            continue
        with open(os.path.join(out, name), 'wb') as f:
            f.write(data)
        for d, piece in zip(dirs, split_log(data, start, reached)):
            with open(os.path.join(d, name), 'wb') as f:
                f.write(piece)
    # A mode change is logged once. A second B in ABBA may have no
    # PICTURE line in its slice, although the process is still in B.
    requests = picture_receipts.profiles(launch_ini, [leg['ini'] for leg in legs], state['ini'])
    timeline = picture_receipts.Timeline.read(os.path.join(out, 'vehiclecrew.log')) if requests else None
    for i, (leg, d, marks) in enumerate(zip(legs, dirs, legmarks)):
        check_wave_window(plans[i], opts, marks, os.path.join(d, 'vehiclecrew.log'),
                          modes=requests[i] if requests else {}, timeline=timeline)
        run = dict(scenario=leg['scenario'], variant=leg.get('variant', ''), group=leg.get('group'), stay=leg['stay'], ini=leg['ini'], leg=i + 1, legs=len(legs), dll=kept or dll, built=dll,
                   **loaded, warm=warms[i], difficulty=difficulties[i], keys=leg['keys'],
                   edf_dll=os.path.join(game, 'EDF.dll'), drive_rc=rc, skipped=skipped[i], cycle=None,
                   busy=state['busy'].summary(), **marks)
        with open(os.path.join(d, 'run.json'), 'w', encoding='utf-8') as f:
            json.dump(run, f, indent=1)
    failed = [(names[i], m, why) for i, m in enumerate(legmarks)
              if (why := perf_standard.unfit(m)) or 'windows' not in m and 'ended' not in m]
    for name, marks, why in failed:
        print(f'leg {name} {"invalid sample" if "windows" in marks else "not sampled"}: {why or "not reached"}')
    return rc or (1 if failed else 0)


PLUGIN_OWN = re.compile(r"the plugin's own work \(not the game's own under a hook that only calls through\): ([\d.]+)%")


def legs_table(dirs: list[str]) -> str:
    """summary.md: a row a leg, in order: its frames (mean, a second, over 20 ms, steps a frame), the plugin's own work
    on the game thread (the leg's report.md), the living objects, the process CPU; why a leg has no numbers. A leg's
    error (its run.json's error / key_error: a stack window that failed after the clean one, a key not held) is in its
    own last column, **ERROR** first, its numbers kept but not to be taken as a clean leg's."""
    import perf_report
    out = ['| leg | scenario | warm s | mean ms | fps | over 20 ms | steps a frame | plugin own work | living objects | '
           'process CPU (% of a core) | error |', '|---|---|---|---|---|---|---|---|---|---|---|']
    for d in dirs:
        name = os.path.basename(d)
        try:
            with open(os.path.join(d, 'run.json'), encoding='utf-8') as f:
                run = json.load(f)
        except OSError:
            run = {}
        scenario = run.get('scenario', '?')
        warm = f'{run["warm"]:.0f}' if 'warm' in run else ''
        why = perf_standard.unfit({k: v for k, v in run.items() if k != 'drive_rc'})   # one for the launch: main's exit code says it
        err = '**ERROR** ' + why.replace('|', '/') if why else ''
        if 'cpu' not in run.get('windows', {}):
            why = (run.get('error') or run.get('ended') or 'not reached').replace('|', '/')
            err = err or '**ERROR** not sampled'
            out.append(f'| {name} | {scenario} | {warm} | not sampled: {why} | | | | | | | {err} |')
            continue
        cw = tuple(run['windows']['cpu'])
        log = os.path.join(d, 'vehiclecrew.log')
        fs = perf_report.frame_summary(perf_report.read_perf(log, cw))
        objs = perf_report.read_objects(log, cw)
        cpu = perf_report.read_cpu(os.path.join(d, 'cpu.txt')) if os.path.exists(os.path.join(d, 'cpu.txt')) else {}
        own = ''
        try:
            with open(os.path.join(d, 'report.md'), encoding='utf-8') as f:
                m = PLUGIN_OWN.search(f.read())
            own = f'{m[1]}%' if m else ''
        except OSError:
            pass
        load = cpu.get('total', sum(cpu.values())) / 10 / perf_report.sampled_s(run) if cpu else None
        c = f'{load:.0f}' if cpu else ''
        busy = contention(run, load)
        if busy and perf_standard.read_windows(log, cw):   # the standard ms below stand; this row is by the wall clock
            err += ('; ' if err else '') + busy + ' (this row only: the standard ms are not affected)'
        elif busy:
            err = (err + '; ' if err else '**ERROR** ') + busy
        if not fs:
            out.append(f'| {name} | {scenario} | {warm} | no PERF rows | | | | {own} | '
                       f'{perf_report.objects_text(objs)} | {c} | {err} |')
            continue
        o20 = f'{fs["over20_pct"]:.2f}%' if fs['over20_pct'] is not None else 'n/a'
        spf = f'{fs["steps_per_frame"]:.2f}' if fs['steps_per_frame'] is not None else 'n/a'
        out.append(f'| {name} | {scenario} | {warm} | {fs["mean_ms"]:.2f} | {fs["fps"]:.1f} | {o20} | {spf} | {own} | '
                   f'{perf_report.objects_text(objs)} | {c} | {err} |')
    return '\n'.join(out) + '\n'


def options(argv: list[str]) -> tuple[str, dict]:
    opts = {'dll': DEFAULT_DLL, 'ab': None, 'rounds': 2, 'warm': None, 'cpu': 20, 'stacks': 20, 'interval': 2,
            'difficulty': 1, 'out': None, 'shots': False, 'restore': False, 'ini': [], 'presentmon': None,
            'cycle': 0, 'cycle_stay': 20.0, 'keys': [], 'legs': [], 'leg_timeout': 900.0, 'next_reboot': False,
            'flip': None, 'normal_priority': False, 'audible': False, 'calls': 0, 'stops': [], 'rotate': {}, 'again': None, 'busy_wait': busy_gate.BUSY_WAIT}
    pos = []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in ('--shots', '--restore', '--next-reboot', '--normal-priority', '--audible'):
            opts[a[2:].replace('-', '_')] = True
            i += 1
        elif a == '--calls':
            if i + 1 == len(argv):
                raise SystemExit('--calls needs a value (0, 1 or 2)')
            opts['calls'] = records.parse_mode(argv[i + 1])
            i += 2
        elif a == '--ab':
            opts['ab'] = (os.path.abspath(argv[i + 1]), os.path.abspath(argv[i + 2]))
            i += 3
        elif a == '--flip':
            opts['flip'] = [p.strip() for p in argv[i + 1].split(';') if p.strip()]
            if not opts['flip'] or any('=' not in p for p in opts['flip']):
                raise SystemExit('--flip wants "KEY=VALUE[;KEY=VALUE]"')
            i += 2
        elif a == '--stop':
            opts['stops'].append(argv[i + 1])
            i += 2
        elif a == '--rotate':
            try:
                name, stop = step_ab_report.parse_stop(argv[i + 1])
            except ValueError as e:
                raise SystemExit(f'--rotate {e}') from None
            if not step_ab_report.built(name):
                raise SystemExit(f'--rotate {name}: its module is not in this build')
            opts['rotate'][name] = stop
            i += 2
        elif a == '--again':
            opts['again'] = argv[i + 1].strip()
            if not opts['again'] or opts['again'].startswith('--'):
                raise SystemExit('--again wants the reason for measuring it again')
            i += 2
        elif a in ('--dll', '--out', '--presentmon'):
            opts[a[2:]] = argv[i + 1]
            i += 2
        elif a == '--ini':
            if '=' not in argv[i + 1]:
                raise SystemExit('--ini wants KEY=VALUE')
            opts['ini'].append(argv[i + 1])
            i += 2
        elif a == '--key':
            import drive
            spec, at, ms = drive.key_option(argv[i + 1] if ':' in argv[i + 1] else argv[i + 1] + ':300')
            opts['keys'].append((spec, at, ms))
            i += 2
        elif a in ('--warm', '--cycle-stay', '--leg-timeout', '--busy-wait'):
            try:
                opts[a[2:].replace('-', '_')] = seconds(argv[i + 1], positive=a not in ('--warm', '--busy-wait'))
            except ValueError:
                raise SystemExit(f'{a} {argv[i + 1]}: a finite number of seconds, not negative') from None
            i += 2
        elif a in ('--rounds', '--cycle', '--cpu', '--stacks', '--interval', '--difficulty'):
            try:
                opts[a[2:]] = int(argv[i + 1])
            except ValueError:
                raise SystemExit(f'{a} {argv[i + 1]}: a whole number') from None
            if opts[a[2:]] < 0 or (a in ('--rounds', '--cpu', '--interval') and opts[a[2:]] == 0) or \
                    (a == '--difficulty' and opts[a[2:]] > 4):
                raise SystemExit(f'{a} {argv[i + 1]}: out of range')
            i += 2
        elif a.startswith('--'):
            raise SystemExit(f'unknown option {a}')
        else:
            pos.append(a)
            i += 1
    if opts['restore'] if pos else not opts['restore']:
        raise SystemExit(__doc__)
    legs = [leg_option(p) for p in pos]
    if legs and legs[0]['stay']:
        raise SystemExit(f'{pos[0]}: the first leg has no mission to stay in')
    if opts['flip']:
        if opts['ab'] or opts['cycle']:
            raise SystemExit('--flip is an A/B in one launch: not with --ab or --cycle')
        if opts['stops'] and '--rounds' not in argv:
            reenters = switch_names(opts['flip']) & {k.lower() for k in REENTRY}
            opts['rounds'] = STOP_REENTRY_ROUNDS if reenters else STOP_ROUNDS
        legs = flip_legs(legs, opts['flip'], opts['rounds'])
        if '--cpu' not in argv:
            opts['cpu'] = STOP_CPU if opts['stops'] else FLIP_CPU
    if opts['stops'] and (opts['ab'] or opts['cycle']):
        raise SystemExit('--stop: not with --ab (measure each DLL once, then perf_standard.py compare) or --cycle')
    if opts['rotate']:
        if len(legs) > 1 or opts['flip'] or opts['ab'] or opts['cycle'] or opts['stops']:
            raise SystemExit('--rotate is one scenario in one launch: not with legs, --flip, --ab, --cycle or --stop')
        names = list(step_ab_report.ITEMS)
        opts['ini'] = [f'StepAb={sum(1 << names.index(n) for n in opts["rotate"])}',
                       *dict.fromkeys(f'{step_ab_report.ITEMS[n]}=1' for n in opts['rotate']), *opts['ini']]
        opts['stacks'] = 0
        if '--cpu' not in argv:
            opts['cpu'] = ROTATE_CPU
    opts['stops'] = [perf_standard.parse_stop(s, bool(opts['flip'])) for s in opts['stops']]
    if len(legs) > 1:
        for bad, why in ((opts['ab'], '--ab'), (opts['cycle'], '--cycle'), (opts['keys'], '--key (key= on a leg)')):
            if bad:
                raise SystemExit(f'{why} is not for a run of legs: one scenario only')
    elif legs:   # one scenario: as before, its leg options as the run's
        leg = legs[0]
        opts['keys'] += leg['keys']
        if leg['warm'] is not None:
            opts['warm'] = leg['warm']
        if leg['difficulty'] is not None:
            opts['difficulty'] = leg['difficulty']
        opts['ini'] += leg['ini']
    opts['legs'] = legs
    # Recovery only uses the originals saved alongside the lease. The
    # build that placed the files can already have been moved or removed.
    if opts['restore'] or opts['dll'] == 'installed':
        opts['dll'] = None
    elif opts['dll']:
        opts['dll'] = os.path.abspath(opts['dll'])
        if not os.path.isfile(opts['dll']):
            raise SystemExit(f'no DLL at {opts["dll"]} (build it, or --dll installed)')
    if opts['presentmon']:
        opts['presentmon'] = os.path.abspath(opts['presentmon'])
        if not os.path.isfile(opts['presentmon']):
            raise SystemExit(f'no PresentMon at {opts["presentmon"]}')
    if opts['cycle'] and opts['ab']:
        raise SystemExit('--cycle is a load run: not with --ab')
    return (legs[0]['scenario'] if legs else ''), opts


def flip_legs(legs: list[dict], flip: list[str], rounds: int) -> list[dict]:
    """--flip: each leg as A, then 2 x `rounds` - 1 stay legs of it, B (`flip` over its ini=) and A in the order
    AB BA AB BA ...: a steady drift of the scene over the launch (the bench's wave thinning, the camera's view) weighs
    on A's and B's windows alike."""
    names = switch_names(flip)
    for setting in flip:
        key, _, value = setting.partition('=')
        if key.strip().lower() == 'frameratecap':
            if not re.fullmatch(r'-?[0-9]{1,4}', value) or (int(value) not in (-1, 0, 1) and not 61 <= int(value) <= 1000):
                raise SystemExit('FrameRateCap: use -1, 0, 1 or 61..1000')
        if key.strip().lower() == 'havokmultithread' and value not in ('0', '1'):
            raise SystemExit('HavokMultithread: use 0 or 1')
    fixed = names & {key.lower() for key in FIXED}
    if fixed:
        raise SystemExit('needs a separate launch, cannot --flip: ' + ', '.join(sorted(fixed)))
    stay = not names.intersection(key.lower() for key in REENTRY)
    out = []
    for group, leg in enumerate(legs):
        base = leg['scenario'].replace(':', '_')
        order = [v for r in range(rounds) for v in (('A', 'B') if r % 2 == 0 else ('B', 'A'))]
        seen = {'A': 0, 'B': 0}
        for k, v in enumerate(order):
            seen[v] += 1
            name = f'{base}-{v}{seen[v]}'
            if not k:
                out.append({**leg, 'variant': 'A', 'name': name, 'group': group})
                continue
            out.append({'scenario': leg['scenario'], 'keys': [], 'warm': None, 'difficulty': leg['difficulty'],
                        'ini': [*leg['ini'], *flip] if v == 'B' else list(leg['ini']), 'stay': stay,
                        'variant': v, 'name': name, 'group': group})
    return out


def store_keys(game: str, opts: dict, std: dict) -> list[tuple[str, dict]]:
    """What this launch would add to the kept results: (the name perf_standard.run_legs gives it, its key), one a scenario of an
    A/B, one a leg otherwise. Called with the install mounted, as the game will find it (main). None for legs that stay in the mission of the leg before: what they measure hangs on that one."""
    import drive
    legs = opts['legs']
    if not opts['flip'] and any(leg['stay'] for leg in legs):
        return []
    settings, mode = launch_settings(opts)
    launch = drive.ini_with(game, settings)
    loaded = loaded_plugins(game, opts['dll'])
    with open(os.path.join(ROOT, 'EDF6VehicleCrew.ini'), encoding='utf-8-sig') as f:
        shipped = f.read()
    out = []
    seen = set()
    for name, leg in zip(leg_names(legs), legs):
        if opts['flip'] and leg['group'] in seen:
            continue
        seen.add(leg.get('group'))
        single = len(legs) == 1
        # its own ini= over the launch's as run_legs writes it (one leg: options() has it in the launch's), the mode the launch's
        text = drive.edit_ini(launch, (*(() if single else leg['ini']), f'{records.KEY}={mode}'))
        ini = perf_standard.ini_diff(text.decode('utf-8-sig'), shipped)
        scene = {'scenario': leg['scenario'], 'warm': warm_for(leg['scenario'], leg['warm'] if leg['warm'] is not None else
                                                               opts['warm']),
                 'difficulty': leg['difficulty'] if leg['difficulty'] is not None else opts['difficulty'],
                 'keys': [list(k) for k in (opts['keys'] if single else leg['keys'])],
                 'normal_priority': opts['normal_priority']}
        out.append((perf_standard.group_name(leg['scenario'], leg['group']) if opts['flip'] else name,
                    perf_standard.key_of(dll=loaded['sha256'] or '', turret=loaded['turret_sha256'], scene=scene,
                                         flip=opts['flip'] or [], ini=ini, std=std)))
    return out


def _cached_picture_problem(opts: dict, name: str, hit: dict) -> str | None:
    """Older entries predate activation checks. Verify their own evidence
    without editing the store or starting a replacement measurement."""
    key = hit['key']
    scene = key['scene']['scenario']
    asked = [*opts.get('ini', ()), *(opts.get('flip') or ())]
    legs = opts.get('legs', ())
    for folder, leg in zip(leg_names(legs), legs):
        group = perf_standard.group_name(leg['scenario'], leg['group']) if opts.get('flip') else folder
        if group == name:
            asked.extend(leg['ini'])
    if not picture_receipts.requested(asked):
        return None

    # The cache key already records the complete effective A settings.
    # The unpublished picture keys do not exist in the shipped ini.
    base = [f'{k}={v}' for k, v in key['ini'].items()]
    flip = [f'{k}={v}' for k, v in key['flip']]
    profiles = picture_receipts.profiles(base, [[], flip] if flip else [[]])
    if not profiles:
        return 'no effective picture settings'
    out = hit['out']
    groups = {}
    try:
        for group, run, _ in perf_standard._runs(out):
            if run.get('scenario') == scene:
                groups.setdefault(group, []).append(run)
    except (OSError, ValueError, AttributeError):
        return 'missing or invalid original run.json'
    rows = groups.get(name) or (next(iter(groups.values())) if len(groups) == 1 else [])
    if not rows or len(rows) != hit['result'].get('legs'):
        return 'missing original picture sample(s)'
    if flip and {r.get('variant') for r in rows} != {'A', 'B'}:
        return 'missing original picture comparison side'
    log = picture_receipts.Timeline.read(os.path.join(out, 'vehiclecrew.log'))
    for run in rows:
        if (run.get('sha256') or '') != key['dll'] or run.get('turret_sha256') != key['turret']:
            return 'unmatched original picture build'
        if not (run.get('windows') or {}).get('cpu'):
            return 'missing original CPU window'
        variant = run.get('variant') or ''
        if variant not in (('A', 'B') if flip else ('',)):
            return 'unmatched original A/B variant'
        expected = profiles[1 if variant == 'B' else 0]
        if why := log.check(expected, run):
            return why
    return None


def kept_already(opts: dict, keys: list[tuple[str, dict]]) -> bool:
    """Prints the kept result of each thing this launch would measure; True when all of them are there (nothing to run). An A/B's
    scenarios that are kept leave its legs, the others run."""
    hits = {name: hit for name, key in keys if (hit := perf_standard.find(key))}
    if not hits or (len(hits) < len(keys) and not opts['flip']):
        return False
    for name, hit in hits.items():
        if why := _cached_picture_problem(opts, name, hit):
            raise SystemExit(f'cannot verify kept measurement {hit["id"]}: {why}. No game started.')
        print(perf_standard.entry_text(hit, opts['stops']))
        if hit['stops'] != [s.text for s in opts['stops']]:
            print('the stop line that run was started with: ' + ('; '.join(hit['stops']) or 'none'))
    if len(hits) == len(keys):
        print('measured already, the game not started. --again REASON measures it again')
        return True
    opts['legs'] = [leg for leg in opts['legs']
                    if not opts['flip'] or perf_standard.group_name(leg['scenario'], leg['group']) not in hits]
    return False


def paused_text(busy: dict) -> str:
    pauses = [p for p in busy['pauses'] if 'cause' in p]
    causes = collections.Counter(p['cause'] for p in pauses)
    text = (f'Sampling paused {len(pauses)} times (' + ', '.join(f'{k} {n}' for k, n in causes.items()) + f'), {busy["waited"]:.0f} s waited, '
            f'{busy["voided"]:.0f} s of samples taken again, of the {busy["limit"]:.0f} s allowed. The mission went on meanwhile: one build\'s '
            'seconds after a pause are of a later moment of it.')
    return text + (f' Ended early: {busy["over"]}.' if busy['over'] else '') + '\n'


def conclude(out: str, opts: dict, keys: list[tuple[str, dict]], std: dict, rc: int) -> str:
    """The standard-ms sections of a finished launch, its results kept. A launch that failed is not kept (it may simply run again);
    neither is one asked no question that left no numbers."""
    texts = []
    named = dict(keys)
    busy = {}
    for folder in (out, *(os.path.join(out, n) for n in sorted(os.listdir(out)))):
        if os.path.isfile(os.path.join(folder, 'run.json')):
            with open(os.path.join(folder, 'run.json'), encoding='utf-8') as f:
                busy = json.load(f).get('busy') or {}
            break
    if busy.get('pauses') or busy.get('over'):
        texts.append(paused_text(busy))
    for name, result in perf_standard.results(out, std).items():
        if len(opts['legs']) == 1 and keys:
            name = keys[0][0]   # one run: its folder is `out` itself
        if busy.get('over'):
            result['ended'] = busy['over']
            if result['problem']:
                result['problem'] = f'{busy["over"]}; ' + (result['problem'] if result['seconds'] else 'nothing sampled before that')
        texts.append(perf_standard.text_of(result, opts['stops'], name))
        if name in named and not rc and (not result['problem'] or opts['stops'] and not busy.get('over')):
            entry = perf_standard.keep(named[name], result, out, [s.text for s in opts['stops']], opts['again'])
            texts.append(f'kept as {entry["id"]}\n')
    return '\n'.join(texts)


def rotation(out: str, run: dict, stops: dict[str, float]) -> int:
    """--rotate's verdicts (rotation.md): what the plugin timed, without the segments the machine was too busy in."""
    log = os.path.join(out, 'vehiclecrew.log')
    if not os.path.isfile(log):
        return 1
    with open(log, encoding='utf-8', errors='replace') as rows:
        text, code = step_ab_report.report_run(rows, stops, run)
    if (run.get('busy') or {}).get('pauses'):
        text += '\n' + paused_text(run['busy'])
    with open(os.path.join(out, 'rotation.md'), 'w', encoding='utf-8') as f:
        f.write(text)
    print(text)
    print('saved in', out)
    return code


def loads_report(out: str) -> str:
    """A load run's loads.md: each entry of the launch (perf_report.read_loads), cold first."""
    import perf_report
    with open(os.path.join(out, 'run.json'), encoding='utf-8') as f:
        run = json.load(f)
    text = '\n'.join([f'# {run["scenario"]}: left and entered again {run["cycle"]} times', '',
                      *perf_report.loads_text(perf_report.read_loads(os.path.join(out, 'vehiclecrew.log')))]) + '\n'
    with open(os.path.join(out, 'loads.md'), 'w', encoding='utf-8') as f:
        f.write(text)
    return text


def ab_runs(game: str, scenario: str, out: str, opts: dict) -> int:
    """--ab: the two DLLs by turns, a launch each."""
    import perf_report
    why = ab_turrets(game, *opts['ab'])
    if why:
        raise SystemExit(why)
    opts['stacks'] = 0
    dirs = []
    rc = 0
    for k in range(opts['rounds']):
        for name, dll in zip('AB', opts['ab']):
            d = os.path.join(out, f'{k}{name}')
            print(f'--- round {k + 1}/{opts["rounds"]} {name}: {dll}', flush=True)
            rc = one_run(game, scenario, d, dll, opts, variant=name)
            dirs.append(d)
            if rc:
                print(f'round {k + 1} {name} failed (exit {rc}): stopping the A/B here')
                break
        if rc:
            break
    table = perf_report.ab_table(dirs)
    with open(os.path.join(out, 'ab.md'), 'w', encoding='utf-8') as f:
        f.write(table)
    print(table)
    print('saved in', out)
    return rc


def legs_summary(out: str, opts: dict) -> str:
    """A run of legs' tables, each leg's report.md written."""
    import perf_report
    dirs = [os.path.join(out, n) for n in leg_names(opts['legs'])]
    for d in dirs:
        with open(os.path.join(d, 'run.json'), encoding='utf-8') as f:
            if 'cpu' in json.load(f).get('windows', {}):
                perf_report.report(d)
                print('report:', os.path.join(d, 'report.md'))
    table = legs_table(dirs)
    variants = [leg.get('variant', '') for leg in opts['legs']]
    for v in sorted(set(variants)):   # a scaling table a variant (--flip: A and B each), not the legs mixed
        scaling = perf_report.scaling_table([d for d, w in zip(dirs, variants) if w == v])
        if scaling:
            table += '\n' + (scaling.replace('## Scaling', f'## Scaling, {v}', 1) if v else scaling)
    if opts['flip']:
        table += '\n' + perf_report.flip_table(dirs, opts['flip'])
    return table


def main(argv: list[str]) -> int:
    if '--help' in argv or '-h' in argv:
        print(__doc__)
        return 0
    scenario, opts = options(argv)
    game = gamedir.find_or_dev()
    import drive
    import gen
    import perf_report
    drive.BELOW_NORMAL = not opts['normal_priority']
    if opts['restore']:
        with gamelease.lease(game, 'perfrun --restore'), drive.test_mount(game):
            if drive.game_pids():
                raise SystemExit('the game is running: close it first')
            print('the range mission put back' if gen.restore_scenario(game) else 'no range mission kept to put back')
            whole = drive.restore_placed(game)   # the placed DLLs and ini, the autopilot
        return 0 if whole else 1
    judged = not opts['ab'] and not opts['cycle'] and not opts['rotate']
    for path, target in ((SAMPLER, 'rip_sampler'), (AUTOPILOT, 'EDF6Autopilot'),
                         *(((perf_standard.RULER, 'perf_ruler'),) if judged else ())):
        if not os.path.isfile(path):   # both EXCLUDE_FROM_ALL: build.cmd alone does not make them
            raise SystemExit(f'no {path}: cmake --build build --target {target}')
    std = perf_standard.standard() if judged else {}
    if opts['out'] and os.path.isdir(opts['out']) and os.listdir(opts['out']):
        raise SystemExit(f'--out {opts["out"]}: not empty. An earlier run\'s files would be written over, or read as this one\'s')
    stamp = time.strftime('%m%d-%H%M%S')
    several = len(opts['legs']) > 1
    out = os.path.abspath(opts['out'] or os.path.join(ROOT, 'tmp', 'perf', f'legs-{stamp}' if several else
                                                      f'{scenario.replace(":", "_")}-{stamp}'))
    # One lease, one mount: the kept results are looked up by the very files and ini the launch then runs with.
    with gamelease.lease(game, 'perfrun ' + ' '.join(argv)), drive.test_mount(game):
        keys = store_keys(game, opts, std) if judged else []
        if not opts['again'] and kept_already(opts, keys):
            return 0
        if opts['ab']:
            return ab_runs(game, scenario, out, opts)
        rc = multi_run(game, opts['legs'], out, opts['dll'], opts) if several else one_run(game, scenario, out, opts['dll'], opts)
    if several:
        text = legs_summary(out, opts) + '\n' + conclude(out, opts, keys, std, rc)
        with open(os.path.join(out, 'summary.md'), 'w', encoding='utf-8') as f:
            f.write(text)
        print(text)
        print('saved in', out)
        return rc
    if opts['cycle']:
        print(loads_report(out))
        print('saved in', out)
        return rc
    with open(os.path.join(out, 'run.json'), encoding='utf-8') as f:
        run = json.load(f)
    if opts['rotate']:
        return rotation(out, run, opts['rotate']) or rc
    if 'windows' in run or run.get('ended'):   # ended with nothing: its verdict (UNCLEAR) and why
        text = (perf_report.report(out) + '\n' if 'windows' in run else '') + conclude(out, opts, keys, std, rc)
        with open(os.path.join(out, 'report.md'), 'w', encoding='utf-8') as f:
            f.write(text)
        print(text)
    print('saved in', out)
    return rc


if __name__ == '__main__':
    sys.exit(live_place.run(lambda: main(sys.argv[1:]), __file__))
