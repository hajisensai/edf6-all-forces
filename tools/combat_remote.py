"""PVE side of combat_bench. Build and analyze on the leased Windows VM, run only the silent capture locally."""
from __future__ import annotations

from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import threading
import uuid

import remote_check as rc

ROOT = Path(rc.ROOT)
BINARIES = ('Mods/Plugins/EDF6VehicleCrew.dll', 'Mods/Plugins/EDF6AutoTurret.dll',
            'tools/EDF6Autopilot.dll', 'rip_sampler.exe')
CAPTURE = ('run.json', 'vehiclecrew.log', 'cpu.txt', 'gpu.csv', 'stacks.txt')
REPORTS = ('combat.json', 'budget170.json', 'summary.md', 'stacks.md')
q = shlex.quote


@contextmanager
def leased(cfg, name):
    """Same host protocol as remote_check, deliberately no local compile fallback."""
    lease = f'{name}-{os.getpid()}'
    def call(action, **kw):
        return rc.ssh(cfg['host_ssh'], f'{cfg["lease_cmd"]} {action} {q(lease)}', **kw)

    stop = threading.Event()
    def renew():
        while not stop.wait(rc.RENEW_S):
            if call('renew', capture_output=True).returncode:
                print('PVE lease renewal failed', file=sys.stderr, flush=True)

    result = call('acquire').returncode
    if result == rc.BUSY:
        raise SystemExit('PVE busy. No local build or game started.')
    try:
        if result:
            raise SystemExit('Cannot start PVE build VM')
        threading.Thread(target=renew, daemon=True).start()
        yield
    finally:
        stop.set()
        call('release', check=True)


def execute(args, out, capture):
    """A dedicated incremental worktree. The build, map cache and reports all stay off the tracked tree."""
    config = args.pve_config or ROOT / 'build' / 'pve-combat.json'
    if not config.is_file() and not args.pve_config:
        config = Path(rc.CONFIG)
    if not config.is_file():
        raise SystemExit('Use --pve-config with a remote-check.json as described in tools/remote_check.py')
    cfg = json.loads(config.read_text(encoding='utf-8-sig'))
    vm, repo = cfg['ssh'], cfg['repo']
    name = 'combat-' + hashlib.sha256(str(ROOT).encode()).hexdigest()[:12]
    wt = f'{cfg["worktrees"]}/{name}'
    jobs = int(cfg['env'].get('EDF6_GENTLE_CORES', 12))
    if not (1 <= jobs <= 128) or not cfg['env'].get('EDF6_DIR') or any(
            not re.fullmatch('[A-Z_][A-Z0-9_]*', key) for key in cfg['env']):
        raise SystemExit('Check the build environment, EDF6_DIR and EDF6_GENTLE_CORES in the PVE config')
    env = ' '.join(f'{key}={q(str(value))}' for key, value in cfg['env'].items())
    def remote(command, check=True):
        return rc.ssh(vm, f'cd {q(wt)} && export {env} PYTHONUTF8=1 && {command}', check=check)

    def transfer(*paths):
        subprocess.run(['scp', '-q', *rc.SSH_OPTS, *paths], check=True)

    # This job sends the committed revision only. In particular, local logs, personal settings and
    # untracked files never become part of the repository pushed to the build VM.
    if rc._git('status', '--porcelain', '--untracked-files=no'):
        raise SystemExit('PVE combat builds use committed files. Commit the intended changes first.')
    revision = rc._git('rev-parse', 'HEAD')
    key = rc._git('rev-parse', 'HEAD:pylib')[:16]
    build = ROOT / 'build'
    assets = build / ('combat-range-' + key)
    build.mkdir(exist_ok=True)
    with leased(cfg, name):
        # No forced checkout or cleaning of unrelated worktrees. Refuse overlapping runs on this checkout.
        rc.ssh(vm, f'mkdir -p {q(cfg["worktrees"])} && mkdir {q(wt + ".busy")}', check=True)
        try:
            subprocess.run(['git', '-C', ROOT, 'push', '-q', f'{vm}:{repo}',
                            f'{revision}:refs/heads/rc/{name}/{revision}'], check=True)
            rc.ssh(vm, f'if [ -e {q(wt)}/.git ]; then git -C {q(wt)} checkout -q --detach {revision}; '
                       f'else git -C {q(repo)} worktree add -q --detach {q(wt)} {revision}; fi', check=True)
            configure = ('EDF6_CONFIGURE_ONLY=1 cmd //d //c build.cmd "-DEDF6_GAME_DIR=$EDF6_DIR" '
                         '"-DEDF6_NATIVE_DLL=$EDF6_DIR/EDF.dll"')
            compile_cmd = (f'cmd //d //c "call tools\\\\msvc-x64-env.cmd && cmake --build build -j {jobs} '
                           ' --target EDF6VehicleCrew EDF6AutoTurret EDF6Autopilot rip_sampler edf6cmpl"')
            print(f'PVE {revision[:10]} -j{jobs}', flush=True)
            remote(f'mkdir -p build && ( {configure} && {compile_cmd} ) >build/combat-build.log 2>&1 '
                   '|| { tail -20 build/combat-build.log; exit 1; }; tail -3 build/combat-build.log')
            if not assets.is_dir():
                folder = f'build/combat-range-{key}'
                remote(f'test -f {folder}/manifest.json || python tools/combat_bench.py --prepare-range {folder}')
                with tempfile.TemporaryDirectory(dir=build) as tmp:
                    subprocess.run(['scp', '-q', '-r', *rc.SSH_OPTS, f'{vm}:{wt}/{folder}', tmp], check=True)
                    (Path(tmp) / assets.name).rename(assets)
            # Stage all binaries before publishing them, so an interrupted transfer never starts a partial run.
            with tempfile.TemporaryDirectory(dir=build) as tmp:
                transfer(*(f'{vm}:{wt}/build/{path}' for path in BINARIES), tmp)
                for path in BINARIES:
                    dest = build / path
                    dest.parent.mkdir(parents=True, exist_ok=True)
                    os.replace(Path(tmp) / dest.name, dest)
            if args.dry_run:
                return 0
            status = capture(assets)
            if not (out / 'run.json').exists():
                return status or 1
            run = 'build/combat-' + uuid.uuid4().hex
            remote('mkdir ' + run)
            transfer(*(out / path for path in CAPTURE if (out / path).is_file()), f'{vm}:{wt}/{run}/')
            result = remote('python tools/combat_bench.py --report ' + run, check=False)
            available = rc.ssh(vm, f'ls -1 {q(wt + "/" + run)}', capture_output=True, text=True, check=True).stdout.splitlines()
            reports = [f'{vm}:{wt}/{run}/{file}' for file in REPORTS if file in available]
            if reports:
                transfer(*reports, out)
            if not (out / 'combat.json').is_file():
                raise RuntimeError('The remote report was not returned')
            return status or result.returncode
        finally:
            rc.ssh(vm, f'rmdir {q(wt + ".busy")}', check=True)
