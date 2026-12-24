"""The offline checks CI runs (.github/workflows/build.yml), in one command, gentle on the machine it runs on.

  python tools/check.py [--full | --dry-run] [--base REV] [-j N] [--no-build] [--no-ctest] [--no-selftest] [--no-gen]
                        [--normal-priority] [--no-cloud]

  The build in one of the machine's build slots: build.cmd's configure only when build/ is not configured as it would
  be now (configured), then `all` (the plugins, the DLLs, the tools) and only what the chosen tests run (build_targets;
  offline_checks, every test's exe, with --full), each compile through the compile cache the worktrees share
  (cmake/compiler_cache.cmake). Then one pool (pylib/testpool.py) of ctest's tests,
  tools/selftest.py's tests and the generated files' checks, the longest first, each in one of the machine's core slots.
  -j N: the tests at once (default: one a logical core); selftest's take at most SELFTEST_WORKERS of them.
  ctest and selftest run only the tests this branch's changes reach (tools/test_domains.py select_files), chosen once
  the build is done: the files changed since the merge-base with origin/main, uncommitted and
  untracked ones included, against each test's own dependencies (the Python it imports or runs, the files it reads,
  and for a C++ test the sources its exe compiled, from ninja's records). A CMakeLists.txt change selects the tests and
  targets the changed commands name; one it cannot place (flags, if(), a foreach body), a change to cmake/, build.cmd,
  CI, check.py, test_domains.py or the check's own modules (FULL), or no merge-base runs every test. The build of
  `all`, py_compile, the docs' links and the labels' check always run; a generator only when the change reaches its code,
  inputs or output. --full: every test and generator (CI always runs everything). --dry-run: say what would run (needs
  a configured build/), run nothing.
  --base REV: compare with REV instead of the merge-base (--base HEAD: only the uncommitted changes).
  On a PC set up for it, the chosen Python tests a Linux machine can run go to a Claude cloud machine while this PC builds
  and runs the rest; what is not green there runs here after all (tools/cloud_tests.py). --no-cloud: all of them here.
  One check per worktree: a second one while the first is queued or running exits 3 at once.

Why (the maintainer, 2026-11-10: 「太慢了 ... 特别吃性能，电脑很卡」):
- Idle priority (Windows) for this process and everything it starts (the compiler, ctest, every test, selftest's
  workers): one job object the kernel holds at IDLE_PRIORITY_CLASS, so no child raises itself (pylib/checklock.py
  gentle). Before 2026-12-01 the class was asked through a truncated handle and never set: every check ran at normal
  priority, above the perfrun game's below normal (live run 4: the game on 0.02-0.11 of a core). While the game runs
  (EDF6.exe, a test's or the user's) the job keeps off game_cores() of the cores: the graphics driver's threads in the
  game run at THREAD_PRIORITY_IDLE, below any busy idle-class process, and the game waits on them.
- No more tests at once on the machine than it has cores (pylib/checklock.py core slots, one a test, shared test by
  test by every check and selftest.py): every worktree's session ran its own ctest -j 8 + selftest -j 8 at once, 16
  cores asked for 32+ processes and each run took 3-7 times as long. 2026-11-26 (「太慢了，特别是并发」): one whole
  check at a time made the second session wait for the first's build and its last long test; now two builds at once
  (build slots) and the sessions' tests share the cores, a waiting slot wakes on its release (a kernel wait, no poll).
- ctest's and selftest's tests in one pool, the longest first: two pools side by side each ended on its own longest
  tests with the other's cores idle; one pool keeps the cores busy till the end.
- Only the tests a change can affect (2026-11-24: 「类似的测试优化都要做。太慢了，性能浪费很严重」): a src/-only branch
  built every model for 10+ minutes in ctest and selftest. 2026-11-26 (「check.py 太长了 ... 十分钟太浪费时间了」):
  by domain, any pylib/ or tools/ change still selected ~all of both and CMakeLists.txt / common/ ran everything in
  two of three merges; by file, a test runs when a file it depends on changed.
- Only what the chosen tests run, through a compile cache the worktrees share (2026-12-01: 「慢你倒是优化啊，太慢了」):
  every check configured again and built all 1931 steps (every test's exe, offline_checks); a cold -j4 build took 131 s
  to configure and 777 s to compile. A new worktree's first check of a one-file change now builds 843 steps from the
  cache (the measures: docs/agent-rules-detail.md 验证).
Each part's output goes to build/check-<part>.log; the failures' tails are printed at the end. Exit 1 on a failure,
3 when this worktree's check is already queued or running.
"""
from __future__ import annotations

import contextlib
import json
import os
import re
import shutil
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, 'build')
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
# The children (selftest, the generators, ctest's tests) get the module folders from PYTHONPATH; same list as tools/_paths.py
# and CMakeLists.txt (edf6_test_pythonpath).
os.environ['PYTHONPATH'] = os.pathsep.join([os.path.join(ROOT, d) for d in _paths.MODULE_DIRS]
                                           + ([os.environ['PYTHONPATH']] if os.environ.get('PYTHONPATH') else []))
import checklock  # noqa: E402
import gamedir  # noqa: E402
import heartbeat  # noqa: E402
import procpriority  # noqa: E402
import cloud_tests  # noqa: E402
import test_domains  # noqa: E402  (tools/, this script's folder)
import testpool  # noqa: E402

BUSY = 3   # exit code: this worktree's check is already queued or running

# (a generator's command line, the files it rewrites that must then be unchanged in git; None: it checks itself)
GENERATED = [
    (['tools/gen_calls.py'], ['src/calls.inc', 'src/sortie_pass.inc', 'src/barrage_kind.inc']),
    (['tools/gen_config.py', '--check'], None),
    (['tools/gen_i18n.py', '--check'], None),
    (['tools/gen_stores.py'], ['src/stores.inc']),
    (['tools/gen_cockpit_fields.py', '--check'], None),
    (['tools/gen_vehicle_shields.py', '--check'], None),
    (['tools/gen_spawn_catalog.py', '--check'], None),
    (['tools/gen_npc_tiers.py', '--check'], None),
    (['tools/gen_pvp_units.py', '--check'], None),
    (['tools/gen_nozzles.py', '--check'], None),
    (['tools/gen_katyusha_cab.py', '--check'], None),
    (['tools/gen_barga_reach.py', '--check'], None),
    (['tools/gen_mech_parts.py', '--check'], None),
    (['tools/gen_ground_parts.py', '--check'], None),
    (['tools/gen_py_consts.py', '--check'], None),
    (['tools/gen_weapon_series.py', '--check'], None),
    (['tools/gen_zw_vehicles.py', '--check'], None),
    (['tools/gen_worldmap.py', '--check'], None),
]   # gen_checks also runs tools/doc_links_check.py and test_domains' --check, on every run


def game_defines() -> tuple[list[str], str | None]:
    """The -D the build configures with: the game pylib/gamedir finds, so the native audits (ctest's tests given
    ${EDF6_NATIVE_DLL} / ${EDF6_GAME_DIR}) read its EDF.dll and data instead of skipping. They only read the files,
    the game may be running. No game (CI): both empty, those tests skip. Raises on an EDF.dll that is not the one
    the plugins support: the audits would compare the sources with the wrong bytes."""
    game = gamedir.find()
    if not game:
        return ['-DEDF6_GAME_DIR=', '-DEDF6_NATIVE_DLL='], None
    stamp = gamedir.edf_stamp(game)
    if stamp != gamedir.EDF_STAMP:
        raise SystemExit(f'check.py: {os.path.join(game, "EDF.dll")} TimeDateStamp {stamp and hex(stamp)} is not the supported '
                         f'{gamedir.EDF_STAMP:#x}: update the game or point EDF6_DIR at a supported install')
    game = game.replace(os.sep, '/')
    return [f'"-DEDF6_GAME_DIR={game}"', f'"-DEDF6_NATIVE_DLL={game}/EDF.dll"'], game


def msvc_env(env: dict) -> dict:
    """`env` with tools/msvc-x64-env.cmd's toolchain (cl, ninja and VS's CMake on PATH) and English compiler output."""
    out = subprocess.run(f'call "{os.path.join(ROOT, "tools", "msvc-x64-env.cmd")}" >nul && set', shell=True, env=env,
                         capture_output=True, text=True, encoding='utf-8', errors='replace')
    if out.returncode:
        raise SystemExit(f'check.py: tools/msvc-x64-env.cmd failed ({out.returncode}): {out.stderr.strip()}')
    got = dict(line.split('=', 1) for line in out.stdout.splitlines() if '=' in line[1:])
    return {**got, 'VSLANG': '1033'}


def configured(defines: list[str], cache_text: str) -> bool:
    """build/'s CMakeCache.txt (`cache_text`) is what build.cmd with `defines` would configure now: the same generator,
    build type and -D values, and the compile cache that configure took (cmake/compiler_cache.cmake
    EDF6_COMPILE_CACHE) still the one there is. Then the build runs cmake again only when a CMake file changed
    (build.ninja's own rule), not on every check. A PATH / FILEPATH entry is compared as a path: CMake writes the
    drive letter upper case (gamedir finds d:/steam/..., the cache holds D:/steam/...)."""
    entries = {name: (kind, value) for name, kind, value in re.findall(r'^([\w.-]+):([A-Z]+)=(.*)$', cache_text, re.M)}
    want = {'CMAKE_GENERATOR': 'Ninja', 'CMAKE_BUILD_TYPE': 'RelWithDebInfo'}
    for d in defines:
        name, _, value = d.strip('"')[2:].partition('=')
        want[name.split(':')[0]] = value

    def same(name: str, value: str) -> bool:
        kind, have = entries.get(name, ('', None))
        if have is None or kind not in ('PATH', 'FILEPATH') or not (have and value):
            return have == value
        return os.path.normcase(os.path.normpath(have)) == os.path.normcase(os.path.normpath(value))

    if not all(same(k, v) for k, v in want.items()) or 'EDF6_COMPILE_CACHE' not in entries:
        return False
    cache = {name: value for name, (_, value) in entries.items()}
    took, asked = cache['EDF6_COMPILE_CACHE'], cache.get('EDF6_SCCACHE', '')
    if asked == '0':
        return True
    if took:
        return os.path.isfile(took)
    return not (asked and os.path.isfile(asked)) and not shutil.which('sccache')


def build_targets(sel: dict, tests: list[dict], pool: list[dict], known: set[str], build: str = BUILD) -> list[str]:
    """What the build makes: all (the plugins, the DLLs, the tools every check builds) and, on a full run,
    offline_checks (every test's exe); else only for the chosen tests (`pool`: testpool.ctest_tests, for their
    fixtures' setups) the files in build/ they run or are given (`tests`: test_domains.ctest_tests) that ninja makes
    (`known`: its targets), the targets the change compiles a source of, and those a CMake change names."""
    if sel['full']:
        return ['all', 'offline_checks']
    want = testpool.ctest_wanted(pool, set(sel['ctest']))
    files = test_domains.build_outputs(tests, want, build)
    changed = set(sel['files'])
    compiled = {t for t, srcs in sel['cpp'][0].items() if srcs & changed}
    lower = {k.lower(): k for k in known}
    named = {lower[n.lower()] for n in sel['cmake'] if n.lower() in lower}
    return ['all', *sorted(((files | compiled) & known) | named)]


def native_tests() -> set[str]:
    """ctest's tests that read the game: any argument or environment naming the configured EDF.dll / game dir."""
    out = subprocess.run(['ctest', '--test-dir', BUILD, '--show-only=json-v1'], cwd=ROOT, capture_output=True,
                         text=True, encoding='utf-8', errors='replace').stdout
    try:
        tests = json.loads(out).get('tests', [])
    except ValueError:
        return set()
    cache = {}
    with open(os.path.join(BUILD, 'CMakeCache.txt'), encoding='utf-8', errors='replace') as f:
        for line in f:
            m = re.match(r'(EDF6_GAME_DIR|EDF6_NATIVE_DLL):\w+=(.*)', line.strip())
            if m and m.group(2):
                cache[m.group(1)] = m.group(2)
    if not cache:
        return set()
    names = set()
    for t in tests:
        props = ' '.join(str(p.get('value')) for p in t.get('properties', []))
        if any(v in ' '.join(t.get('command') or []) + props for v in cache.values()):
            names.add(t['name'])
    return names


def ctest_outcomes(log: str) -> dict[str, str]:
    out = {}
    with open(log, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = re.search(r'Test\s+#\d+: (\S+) \.*\s*(\*\*\*\w+|Passed)', line)
            if m:
                out[m.group(1)] = m.group(2).lstrip('*')
    return out


def _git(*args: str) -> tuple[int, str]:
    r = subprocess.run(['git', '-c', 'core.quotepath=off', *args], cwd=ROOT, capture_output=True, text=True,
                       encoding='utf-8', errors='replace')
    return r.returncode, r.stdout


BASE: str | None = None   # --base REV


def base_of() -> str:
    """The commit the changes are counted from: --base REV, else the merge-base of HEAD and origin/main ('' without)."""
    code, base = _git('rev-parse', '--verify', BASE + '^{commit}') if BASE else _git('merge-base', 'HEAD', 'origin/main')
    return '' if code else base.strip()


def changed_files() -> tuple[list[str], set[str], str | None]:
    """This branch's changes: the files changed since the merge-base with origin/main (committed or not, both sides
    of a rename) and the untracked ones, and those of them that are gone; (files, deleted, None), or ([], set(), why)
    when there is no base to compare with."""
    base = base_of()
    if not base:
        return [], set(), f'no commit {BASE}' if BASE else 'no merge-base with origin/main (git fetch origin?)'
    code, diff = _git('diff', '--name-only', '--no-renames', base)
    code2, new = _git('ls-files', '--others', '--exclude-standard')
    if code or code2:
        return [], set(), f'git diff against the merge-base {base[:10]} failed'
    files = sorted({f for f in (diff + new).splitlines() if f})
    return files, {f for f in files if not os.path.exists(os.path.join(ROOT, f))}, None


def cmake_change(files: list[str], names: set[str]) -> tuple[set[str], str | None]:
    """What this branch's change to the CMakeLists.txt files selects (test_domains.cmake_effects): (the tests and
    targets it names, None), or (set(), why): run everything."""
    out: set[str] = set()
    base = base_of()
    for f in test_domains.CMAKE_FILES:
        if f not in files:
            continue
        code, old = _git('show', f'{base}:{f}')
        code2, diff = _git('diff', '-U0', base, '--', f)
        if code2:
            return set(), f'git diff {f} failed'
        try:
            with open(os.path.join(ROOT, f), encoding='utf-8') as h:
                new = h.read()
        except OSError:
            new = ''
        got, why = test_domains.cmake_effects('' if code else old, new, *test_domains.diff_sides(diff), names)
        if why:
            return set(), f'{f}: {why}'
        out |= got
    return out, None


def plan(argv: list[str]) -> dict:
    """The tests to run: test_domains.select_files's answer for this branch's changes, from the code as it is now
    (every test's dependencies, the build's records of what each C++ target compiled) and the build configured."""
    started = time.perf_counter()
    if '--full' in argv:
        return {'full': '--full'}
    files, deleted, why = changed_files()
    why = why or test_domains.full_change(files)
    if why:
        return {'full': why}
    repo = test_domains.Repo()
    deps = test_domains.test_deps(BUILD, repo)
    cpp = test_domains.cpp_files(BUILD)
    names = None
    if test_domains.SELFTEST in files:   # which of its tests and helpers the change is in
        code, diff = _git('diff', '-U0', base_of(), '--', test_domains.SELFTEST)
        with open(os.path.join(ROOT, test_domains.SELFTEST), encoding='utf-8') as f:
            names = test_domains.changed_names(f.read(), test_domains.diff_lines(diff)) if not code else None
    cmake = cmake_change(files, {n.lower() for n in deps['ctest']} | repo.target_names)
    sel = test_domains.select_files(files, deps, cpp, deleted, names, cmake)
    sel.update(files=files, deleted=deleted, deps=deps, repo=repo, cpp=cpp, cmake=cmake[0],
               seconds=time.perf_counter() - started)
    return sel


def say_plan(sel: dict) -> None:
    if sel['full']:
        print(f'check.py: every test ({sel["full"]})', flush=True)
        return
    every = {part: len(sel['deps'][part]) for part in ('ctest', 'selftest')}
    n = len(sel['files'])
    print(f'check.py: the tests {n} changed file{"s" * (n != 1)} reach (tools/test_domains.py select_files, '
          f'{sel["seconds"]:.0f} s; --full for all):')
    for d, files in sorted(sel['domains'].items()):
        print(f'  changed {d:16} {", ".join(files[:3])}{f" (+{len(files) - 3})" if len(files) > 3 else ""}')
    if sel['cmake']:
        names = sorted(sel['cmake'])
        print(f'  CMake   names {", ".join(names[:6])}{" ..." if len(names) > 6 else ""}')
    if 'selftest_names' in sel:
        names = sel['selftest_names']
        print(f'  selftest.py changed in {", ".join(names[:6])}{" ..." if len(names) > 6 else ""}')
    for part in ('ctest', 'selftest'):
        print(f'  {part}: {len(sel[part])} of {every[part]} tests')
    sys.stdout.flush()


def run(cmd: list[str] | str, log: str, env: dict | None = None, shell: bool = False) -> tuple[int, float]:
    started = time.perf_counter()
    with open(log, 'w', encoding='utf-8', errors='replace') as out:
        code = subprocess.call(cmd, cwd=ROOT, stdout=out, stderr=subprocess.STDOUT, env=env, shell=shell)
    return code, time.perf_counter() - started


def build(argv: list[str], defines: list[str], jobs: int, log: str, env: dict) -> tuple[int, float, dict | None]:
    """Configure build/ only when it is not configured as build.cmd would now (configured; else build.ninja's own rule
    runs cmake again on a CMake change), choose the tests (plan: from the code on disk and that configure), then build
    only what they need (build_targets), `jobs` compiles at once, each through the compile cache the worktrees share
    (cmake/compiler_cache.cmake). (exit code, seconds, the plan; None when the build failed before it)."""
    started = time.perf_counter()
    tools = msvc_env(env)
    path = next((v for k, v in tools.items() if k.upper() == 'PATH'), None)
    ninja, cmake = (shutil.which(n, path=path) or n for n in ('ninja', 'cmake'))   # Windows looks in this PATH
    with open(log, 'w', encoding='utf-8', errors='replace') as out:
        def step(cmd: list[str] | str, **kw) -> int:
            out.write(f'> {cmd if isinstance(cmd, str) else subprocess.list2cmdline(cmd)}\n')
            out.flush()
            return subprocess.call(cmd, cwd=ROOT, stdout=out, stderr=subprocess.STDOUT, **kw)

        try:
            with open(os.path.join(BUILD, 'CMakeCache.txt'), encoding='utf-8', errors='replace') as f:
                cache = f.read()
        except OSError:
            cache = ''
        if configured(defines, cache):
            code = step([ninja, '-C', BUILD, 'build.ninja'], env=tools)   # cmake again only on a CMake change
        else:
            code = step(f'call "{os.path.join(ROOT, "build.cmd")}" {" ".join(defines)}', shell=True,
                        env={**env, 'EDF6_CONFIGURE_ONLY': '1'})
        if code:
            return code, time.perf_counter() - started, None
        sel = plan(argv)
        say_plan(sel)
        sel['cloud'] = send_to_cloud(argv, sel)   # now: the machine works, or gets ready, while this PC compiles
        if sel['full']:
            targets = ['all', 'offline_checks']
        else:
            listing = subprocess.run([ninja, '-C', BUILD, '-t', 'targets', 'all'], env=tools, capture_output=True,
                                     text=True, encoding='utf-8', errors='replace')
            known = {line.rsplit(': ', 1)[0] for line in listing.stdout.splitlines() if ': ' in line}
            targets = build_targets(sel, test_domains.ctest_tests(BUILD), testpool.ctest_tests(BUILD), known)
        print(f'check.py: building {len(targets)} target{"s" * (len(targets) != 1)} ({", ".join(targets[:4])}'
              f'{" ..." if len(targets) > 4 else ""})', flush=True)
        code = step([cmake, '--build', BUILD, '-j', str(jobs), '--target', *targets], env=tools)
    return code, time.perf_counter() - started, sel


def tail(log: str, lines: int = 60) -> str:
    try:
        with open(log, encoding='utf-8', errors='replace') as f:
            return ''.join(f.readlines()[-lines:])
    except OSError:
        return ''


def generators(sel: dict) -> list[tuple[list[str], list[str] | None]]:
    """The GENERATED steps this change reaches (each generator's code, inputs and output: test_domains
    generator_deps); all of them on a full run."""
    if sel['full']:
        return list(GENERATED)
    return [g for g in GENERATED if sel['hits'](test_domains.generator_deps(sel['repo'], g[0][0]))]


def gen_checks(log: str, sel: dict) -> tuple[int, float]:
    """py_compile of every tracked Python file, the generators the change reaches, the docs' links, and the test labels
    (test_domains --check, from the dependencies the selection already computed)."""
    started = time.perf_counter()
    failed = 0
    with open(log, 'w', encoding='utf-8', errors='replace') as out:
        py = [p for p in subprocess.run(['git', '-c', 'core.quotepath=off', 'ls-files', 'tools', 'pylib', 'testrange',
                                         'autoturret/tools', 'autoturret/third_party/edf6-cpk'],
                                        cwd=ROOT, capture_output=True, text=True, encoding='utf-8').stdout.splitlines()
              if p.endswith('.py')]
        chosen = generators(sel)
        out.write(f'generators: {len(chosen)} of {len(GENERATED)} ({", ".join(a[0] for a, _ in chosen) or "none"}); '
                  f'skipped: {", ".join(a[0] for a, _ in GENERATED if (a, _) not in chosen) or "none"}\n')
        # py_compile writes its .pyc under a cache of its own: in the tree's __pycache__ it raced the tests importing the
        # same modules beside it (2026-12-05, a fresh checkout on the build VM: WinError 5 renaming maptexpool's .pyc)
        compiled = {**os.environ, 'PYTHONPYCACHEPREFIX': os.path.join(BUILD, 'py_compile-cache')}
        steps = [([sys.executable, '-m', 'py_compile', *py], None, compiled)]
        steps += [([sys.executable, *args], files, None) for args, files in chosen]
        steps += [([sys.executable, 'tools/doc_links_check.py'], None, None)]   # docs <-> code paths (eng-12)
        for cmd, files, env in steps:
            out.write(f'$ {" ".join(cmd[:4])}\n')
            out.flush()
            code = subprocess.call(cmd, cwd=ROOT, stdout=out, stderr=subprocess.STDOUT, env=env)
            if code == 0 and files:
                code = subprocess.call(['git', 'diff', '--exit-code', '--', *files], cwd=ROOT, stdout=out,
                                       stderr=subprocess.STDOUT)
            if code:
                out.write(f'FAIL ({code}): {" ".join(cmd[1:])}\n')
                failed += 1
        # every test in a domain, the labels current
        out.write('$ tools/test_domains.py --check (in check.py, on the selection\'s dependencies)\n')
        # A full run needs dependencies only for this audit. Let it share the pool
        # with tests rather than blocking compilation on selecting every test.
        code, text = test_domains.check_report(BUILD, sel.get('deps'), sel.get('repo'))
        out.write(text + '\n')
        if code:
            out.write('FAIL (1): tools/test_domains.py --check\n')
            failed += 1
    return (1 if failed else 0), time.perf_counter() - started


def main(argv: list[str]) -> int:
    # Redirected into a file on a GBK console, a log's stray U+FFFD crashed the report itself: never die printing.
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, 'reconfigure'):
            stream.reconfigure(errors='replace')
    known ={'-j', '--no-build', '--no-ctest', '--no-selftest', '--no-gen', '--normal-priority', '--full', '--dry-run', '--base', '--no-cloud'}
    if any(a.startswith('-') and a not in known for a in argv):
        print(__doc__)
        return 0 if {'-h', '--help'} & set(argv) else 2
    jobs = 0   # 0: one a core the job leaves this process (after gentle() below)
    if '-j' in argv:
        jobs = max(2, int(argv[argv.index('-j') + 1]))
    if '--base' in argv:
        global BASE
        BASE = argv[argv.index('--base') + 1]
    if '--dry-run' in argv:   # on the build as it is (not rebuilt): what a check would run
        if not os.path.isfile(os.path.join(BUILD, 'CTestTestfile.cmake')):
            print('check.py --dry-run: no configured build (build.cmd first)')
            return 2
        sel = plan(argv)
        say_plan(sel)
        for part in ('ctest', 'selftest'):
            if not sel['full']:
                print(f'{part}: ' + ' '.join(sel[part]))
        print('generators: ' + ' '.join(a[0] for a, _ in generators(sel)))
        return 0
    # one job for everything it starts: killed alone, it would leave ctest / selftest running in the same build
    # folder; idle priority the kernel holds; off the game's cores while the game runs (pylib/checklock.py gentle)
    checklock.gentle(idle='--normal-priority' not in argv)
    jobs = jobs or procpriority.usable_cores()
    try:
        with checklock.worktree_once(ROOT):
            return _main(argv, jobs)
    except checklock.Busy as e:
        print(busy_text(e.args[0] if e.args else {}), flush=True)
        return BUSY


def busy_text(who: dict) -> str:
    """What a second check of this worktree says (checklock.Busy's record of the first)."""
    if who.get('pid'):
        since = time.strftime('%H:%M:%S', time.localtime(who.get('since', time.time())))
        first = f'已在排队/运行（pid {who["pid"]}，{since} 起）'
    else:
        first = '已在排队/运行（另一个 check.py 刚拿到这个 worktree 的锁，还没写下 pid；或正在退出）'
    return (f'check.py: {first}: {ROOT} 的检查只跑一套，等它的结果；前一套只覆盖它开跑时（拿到全机检查槽那一刻）的改动，'
            f'之后的改动等它结束再跑一次（exit {BUSY}）')


SELFTEST_WORKERS = 8   # selftest's worker processes at most (each holds what its tests read of the game's data)


def test_jobs(argv: list[str], sel: dict, logs: dict[str, str], env: dict,
              workers: testpool.SelftestWorkers | None) -> list[testpool.Job]:
    """The chosen tests of ctest and selftest and the generated files' checks, as one pool's jobs."""
    jobs: list[testpool.Job] = []
    costs = testpool._load(GEN_COST)
    if '--no-ctest' not in argv and (sel['full'] or sel['ctest']):
        tests = testpool.ctest_tests(BUILD)
        jobs += testpool.ctest_jobs(tests, None if sel['full'] else set(sel['ctest']), testpool.ctest_costs(BUILD),
                                    env, BUILD)
    if workers is not None:
        # every test selftest.py has but those no change selects: a new test the selection does not know yet runs
        names = workers.names()
        skip = set() if sel['full'] else set(sel['deps']['selftest']) - set(sel['selftest'])
        st_costs = testpool._load(SELFTEST_COST)
        jobs += [workers.job(n, st_costs.get(n, testpool.UNKNOWN_COST)) for n in names if n not in skip]
    if '--no-gen' not in argv:
        def gen() -> tuple[str, str]:
            code, _ = gen_checks(logs['gen'], sel)
            return (testpool.FAILED if code else testpool.PASSED), ''
        jobs.append(testpool.Job('gen', 'gen', costs.get('gen', testpool.UNKNOWN_COST), gen))
    return jobs


GEN_COST = os.path.join(BUILD, 'check-gen-cost.json')
SELFTEST_COST = os.path.join(BUILD, 'selftest-cost.json')   # tools/selftest.py's COST_FILE


def _main(argv: list[str], jobs: int) -> int:
    os.makedirs(BUILD, exist_ok=True)
    results: dict[str, tuple[int, float]] = {}
    logs = {k: os.path.join(BUILD, f'check-{k}.log') for k in ('build', 'ctest', 'selftest', 'gen')}
    for log in logs.values():   # a part's log is this run's from its start on: parts_progress() never reads a stale one
        with contextlib.suppress(OSError):
            os.remove(log)
    env = {**os.environ, 'PYTHONIOENCODING': 'utf-8'}
    started = time.perf_counter()
    label = f'tools/check.py ({os.path.basename(ROOT)})'
    # the parts' output goes to their logs: a line every few minutes for whoever watches this run (pylib/heartbeat.py)
    with heartbeat.beating('check.py', lambda: heartbeat.parts_progress(results, logs)):
        print(f'check.py: {ROOT}, {jobs} processes (half the cores), {"normal" if "--normal-priority" in argv else "idle"} priority, '
              f'{checklock.game_cores(os.cpu_count() or 8)} cores left to the game while it runs; logs build/check-*.log',
              flush=True)
        defines, game = game_defines()
        print(f'check.py: native audits {"read " + game if game else "skip (no game found)"}', flush=True)
        if '--no-build' not in argv:
            with checklock.build_slot(label) as waited:   # BUILDS at once on the machine, apart from the tests
                code, seconds, sel = build(argv, defines, jobs, logs['build'], env)
            results['build'] = code, seconds
            print(f"build: {'ok' if not code else 'FAIL'} ({seconds:.0f} s"
                  f"{f', waited {waited:.0f} s for a build slot' if waited >= 1 else ''})", flush=True)
            if code:
                if sel and sel['cloud']:
                    sel['cloud'].stop()
                print(tail(logs['build']))
                return 1
        else:   # chosen now: the code on disk and the build the tests will run
            sel = plan(argv)
            say_plan(sel)
            sel['cloud'] = send_to_cloud(argv, sel)
        cloud = sel['cloud']
        workers = None
        if '--no-selftest' not in argv and (sel['full'] or sel['selftest']):
            workers = testpool.SelftestWorkers(min(SELFTEST_WORKERS, jobs))
        with checklock.running(label) as others:
            if others:
                print(f'check.py: sharing the cores ({checklock.cores()} slots, one a test) with '
                      f'{checklock.say_others(others)}', flush=True)
            env = {**os.environ, 'PYTHONIOENCODING': 'utf-8'}   # HELD now: what a test starts waits for no slot
            try:
                pool = test_jobs(argv, sel, logs, env, workers)
                out = run_pool(pool, jobs, logs, workers, cloud)
            finally:
                if workers is not None:
                    workers.close()
        parts = testpool.parts(pool, out)
        for name in ('ctest', 'selftest', 'gen'):
            if name in parts:
                results[name] = parts[name]
                print(f"{name}: {'ok' if not parts[name][0] else 'FAIL'} ({parts[name][1]:.0f} s)", flush=True)
    failed = [k for k, (code, _) in results.items() if code]
    if 'ctest' in results:
        native = native_tests()
        outcome = ctest_outcomes(logs['ctest'])
        ran = sorted(n for n in native if outcome.get(n) not in (None, 'Skipped'))
        skipped = sorted(n for n in native if outcome.get(n) == 'Skipped')
        print(f'check.py: native audits run {len(ran)}, skipped {len(skipped)}'
              f'{"" if game else " (no game: every native audit skips)"}'
              f'{"" if sel["full"] else f", not selected {len(native) - len(ran) - len(skipped)}"}')
        # the game is here: a selected audit that skips lost its input, it did not pass (the ones no change selected
        # did not run at all)
        if game and skipped:
            print('  skipped with the game present: ' + ', '.join(skipped))
            failed.append('native-skips')
    for k in failed:
        if k not in logs:
            continue
        print(f'\n===== {k} failed: the end of build/check-{k}.log =====')
        print(tail(logs[k]))
    print(f"check.py: {'FAIL ' + ', '.join(failed) if failed else 'all passed'} in {time.perf_counter() - started:.0f} s")
    return 1 if failed else 0


def send_to_cloud(argv: list[str], sel: dict) -> cloud_tests.Sent | None:
    """The chosen Python tests a cloud machine can run, sent there (tools/cloud_tests.py); None: all of them run here."""
    if '--no-cloud' in argv or '--no-ctest' in argv or not (sel['full'] or sel['ctest']):
        return None
    tests = testpool.ctest_tests(BUILD)
    return cloud_tests.send(tests, testpool.ctest_wanted(tests, None if sel['full'] else set(sel['ctest'])),
                            testpool.ctest_costs(BUILD))


def from_cloud(cloud: cloud_tests.Sent) -> None:
    """Waits for the machine and says what it did."""
    cloud.wait()
    again = sorted(cloud.names - set(cloud.green))
    print(f'check.py: {len(cloud.green)} of {len(cloud.names)} tests passed on the cloud machine'
          f'{f" ({cloud.error})" if cloud.error else ""}{f"; {len(again)} run here" if again else ""}', flush=True)
    for name in again[:20]:
        print(f'  {name}: {cloud.refused.get(name, "no answer")}', flush=True)


def run_pool(pool: list[testpool.Job], jobs: int, logs: dict[str, str], workers: testpool.SelftestWorkers | None,
             cloud: cloud_tests.Sent | None = None) -> dict[str, testpool.Result]:
    """The jobs in one pool, `jobs` at once, each in one of the machine's core slots; ctest's and selftest's lines
    and the failures' output into their logs as each ends, and each test's seconds into its part's cost record."""
    n = {part: sum(j.part == part for j in pool) for part in ('ctest', 'selftest')}
    count = {'ctest': 0, 'selftest': 0}
    files = {part: open(logs[part], 'w', encoding='utf-8', errors='replace', newline='\n')
             for part in ('ctest', 'selftest') if n[part]}
    started = time.perf_counter()

    def done(j: testpool.Job, r: testpool.Result) -> None:
        if j.part not in files:
            return
        count[j.part] += 1
        f = files[j.part]
        if j.part == 'ctest':
            f.write(testpool.ctest_line(count['ctest'], n['ctest'], j, r))
            if r.status in testpool.BAD:
                f.write(r.text if r.text.endswith('\n') else r.text + '\n')
        else:
            f.write(r.text)
            f.write(testpool.selftest_line(j.name, r))
        f.flush()
    out: dict[str, testpool.Result] = {}
    try:
        caps = {'selftest': workers.n if workers else 0}
        away = cloud.names if cloud else frozenset()
        out.update(testpool.schedule([j for j in pool if j.part != 'ctest' or j.name not in away], jobs, caps, done))
        if cloud:   # nothing else is left here: what is not green there runs here, and that run is the one that counts
            from_cloud(cloud)
            back = [j for j in pool if j.part == 'ctest' and j.name in away]
            for j in back:
                if j.name in cloud.green:
                    got = cloud.green[j.name]
                    out[j.name] = testpool.Result(testpool.PASSED, 0.0, got['out'])
                    done(j, out[j.name])
            out.update(testpool.schedule([j for j in back if j.name not in cloud.green], jobs, caps, done))
    finally:
        for part, f in files.items():
            rs = [out[j.name] for j in pool if j.part == part and j.name in out]
            bad = [j.name for j in pool if j.part == part and j.name in out and out[j.name].status in testpool.BAD]
            if part == 'ctest':
                f.write(f'\n{len(rs) - len(bad)}/{len(rs)} tests passed ({len(bad)} failed), '
                        f'{sum(r.status == testpool.SKIPPED for r in rs)} skipped\n')
                f.writelines(f'\t{name} (Failed)\n' for name in bad)
            else:
                f.write(f'{len(rs) - len(bad)}/{len(rs)} passed in {time.perf_counter() - started:.0f} s '
                        f'({workers.n if workers else 0} workers)\n')
            f.close()
    took = {part: {j.name: out[j.name].seconds for j in pool if j.part == part and j.name in out
                   and not (cloud and part == 'ctest' and j.name in cloud.green)   # not this PC's seconds
                   and out[j.name].status in (testpool.PASSED, testpool.SKIPPED, testpool.FAILED)}
            for part in ('ctest', 'selftest', 'gen')}
    testpool.save_costs(os.path.join(BUILD, 'check-ctest-cost.json'), took['ctest'])
    testpool.save_costs(SELFTEST_COST, took['selftest'])
    testpool.save_costs(GEN_COST, took['gen'])
    return out


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
