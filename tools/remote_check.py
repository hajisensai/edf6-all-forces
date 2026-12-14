"""Run tools/check.py on the build machine instead of this one (2026-12-05: 「把测试和编译放到pve那边吧」).

  python tools/remote_check.py [check.py's options ...]      e.g. --full, --no-selftest, --base REV
  python tools/remote_check.py --write-labels                tools/test_domains.py --write there, the two files back here

What it does, in order:
  1. Snapshots this worktree into one commit (HEAD + the uncommitted and the untracked, not ignored files; a temporary
     index, so the real index and the working tree are untouched). check.py there sees the same changes against
     origin/main as it would here.
  2. Asks the build machine's host for a lease (`<lease_cmd> acquire <id>`): the host starts the build VM when it is
     off. The host decides when that may happen (on this setup: only while the VM that shares its memory is idle) and
     probes once, without queueing (2026-12-14: 「构建机改成秒探测一次，然后弄不上就不弄了，自动化」): when it may
     not, `acquire` exits 3 within seconds and the same job runs on this machine instead (run_here) - check.py here,
     or for --write-labels the configure / test_domains.py --write / configure here. The lease is renewed every
     4 minutes and given back at the end (`release`), also on Ctrl+C; the host turns the VM off when no lease is left
     and reaps a lease not renewed for 15 minutes (a killed run).
  3. Pushes the snapshot and origin/main to the build machine's repository, checks the snapshot out in the worktree
     named after this one (its build/ stays: incremental builds and the compile cache), and runs check.py there with
     the configured environment (the game folders). Its output streams here; its exit code is this one's.
  4. Copies the remote build/check-*.log into build/remote/ here.

--write-labels runs, in step 3, the configure check.py runs (build.cmd with EDF6_CONFIGURE_ONLY=1 and the game's -D),
tools/test_domains.py --write and the configure again, and copies tests/test_labels.json and cmake/test_labels.cmake
back into this worktree: test_domains reads the configured build (build/CTestTestfile.cmake, build.ninja), which a
worktree whose checks run there does not have here (a bare `cmake -S . -B build` here lists almost no ctest test and
writes labels without them).

The machine-specific part is kept out of the repository, in %APPDATA%/EDF6AllForces/remote-check.json:
  {"host_ssh": "root@<hypervisor>", "lease_cmd": "/usr/local/sbin/edf6-winvm",
   "ssh": "Administrator@<build vm>", "repo": "C:/w/edf6.git", "worktrees": "C:/w/wt",
   "env": {"EDF6_DIR": "C:/game/EDF6", "EDF5_DIR": "...", "EDF41_DIR": "..."}}
The build machine's OpenSSH runs Git Bash as its shell (the commands below are POSIX sh), and has the toolchain
check.py needs (Visual Studio C++ tools, Python 3.12 and CI's packages, git, sccache).
Real-game tests (tools/gamequeue.py, tests/autopilot/drive.py, testrange/run_test.py) stay on the machine with the game.
"""
from __future__ import annotations

import json
import os
import shlex
import shutil
import subprocess
import sys
import threading

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-check.json')
RENEW_S = 240
SSH_OPTS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=30']
LABELS = ('tests/test_labels.json', 'cmake/test_labels.cmake')
BUSY = 3   # the host's acquire: the build machine may not start now (it does not queue)


def _git(*args: str, env: dict | None = None) -> str:
    return subprocess.run(['git', '-C', ROOT, *args], check=True, capture_output=True, text=True,
                          env=env).stdout.strip()


def snapshot() -> str:
    """One commit of the working tree as it is (tracked edits, untracked files not ignored); HEAD when clean."""
    index = _git('rev-parse', '--git-path', 'index')
    tmp = _git('rev-parse', '--git-path', 'remote-check.index')
    index, tmp = (p if os.path.isabs(p) else os.path.join(ROOT, p) for p in (index, tmp))
    if os.path.exists(index):
        shutil.copyfile(index, tmp)
    env = dict(os.environ, GIT_INDEX_FILE=tmp)
    try:
        _git('add', '-A', env=env)
        tree = _git('write-tree', env=env)
    finally:
        if os.path.exists(tmp):
            os.remove(tmp)
    head = _git('rev-parse', 'HEAD')
    if tree == _git('rev-parse', 'HEAD^{tree}'):
        return head
    return _git('commit-tree', tree, '-p', head, '-m', 'remote-check snapshot')


def ssh(target: str, command: str, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(['ssh', *SSH_OPTS, target, command], **kw)


def run_here(labels: bool, argv: list[str]) -> int:
    """The job on this machine: what the build machine would have run, with this machine's game folders."""
    if not labels:
        return subprocess.run([sys.executable, os.path.join(ROOT, 'tools', 'check.py'), *argv], cwd=ROOT).returncode
    configure = ['cmd', '/d', '/c', os.path.join(ROOT, 'build.cmd')]
    env = dict(os.environ, EDF6_CONFIGURE_ONLY='1')
    os.makedirs(os.path.join(ROOT, 'build'), exist_ok=True)
    with open(os.path.join(ROOT, 'build', 'labels-configure.log'), 'w', encoding='utf-8') as log:
        steps = ((configure, log), ([sys.executable, os.path.join(ROOT, 'tools', 'test_domains.py'), '--write'], None),
                 (configure, log))
        for cmd, out in steps:
            rc = subprocess.run(cmd, cwd=ROOT, env=env, stdout=out, stderr=subprocess.STDOUT if out else None).returncode
            if rc:
                break
    print(f'remote_check: --write-labels here exited {rc}', flush=True)
    return rc


def check_args(argv: list[str]) -> list[str]:
    """check.py's options, with --base REV resolved here (HEAD here is the snapshot's parent there)."""
    out, i = [], 0
    while i < len(argv):
        a = argv[i]
        if a == '--base' and i + 1 < len(argv):
            out += ['--base', _git('rev-parse', '--verify', argv[i + 1] + '^{commit}')]
            i += 2
            continue
        if a.startswith('--base='):
            a = '--base=' + _git('rev-parse', '--verify', a.split('=', 1)[1] + '^{commit}')
        out.append(a)
        i += 1
    return out


def main(argv: list[str]) -> int:
    if not os.path.exists(CONFIG):
        print(f'remote_check: no {CONFIG} (see this script\'s docstring)', file=sys.stderr)
        return 2
    with open(CONFIG, encoding='utf-8') as f:
        cfg = json.load(f)
    name = os.path.basename(ROOT)
    lease = f'{name}-{os.getpid()}'
    labels = '--write-labels' in argv
    args = check_args([a for a in argv if a != '--write-labels'])
    if labels and args:
        print('remote_check: --write-labels takes no other option', file=sys.stderr)
        return 2
    host, vm = cfg['host_ssh'], cfg['ssh']
    got = ssh(host, f'{cfg["lease_cmd"]} acquire {shlex.quote(lease)}').returncode
    if got == BUSY:
        print('remote_check: the build machine is not free; running on this machine', flush=True)
        return run_here(labels, [a for a in argv if a != '--write-labels'])
    if got != 0:
        ssh(host, f'{cfg["lease_cmd"]} release {shlex.quote(lease)}')
        print('remote_check: the build machine did not start', file=sys.stderr)
        return 2
    stop = threading.Event()

    def renew() -> None:
        while not stop.wait(RENEW_S):
            ssh(host, f'{cfg["lease_cmd"]} renew {shlex.quote(lease)}', capture_output=True)

    threading.Thread(target=renew, daemon=True).start()
    try:
        snap = snapshot()
        print(f'remote_check: snapshot {snap[:10]} of {name}', flush=True)
        repo, wt = cfg['repo'], f'{cfg["worktrees"]}/{name}'
        q = shlex.quote
        if ssh(vm, f'test -d {q(repo)} || git init -q --bare {q(repo)}').returncode:
            return 2
        push = subprocess.run(['git', '-C', ROOT, 'push', '-q', '--force', f'{vm}:{repo}',
                               f'{snap}:refs/heads/rc/{name}', 'refs/remotes/origin/main:refs/remotes/origin/main'])
        if push.returncode:
            return 2
        prep = (f'if [ -e {q(wt)}/.git ]; then git -C {q(wt)} checkout -q --force --detach {snap} && '
                f'git -C {q(wt)} clean -fdq; else git -C {q(repo)} worktree prune && '
                f'git -C {q(repo)} worktree add -q --detach {q(wt)} {snap}; fi')
        if ssh(vm, prep).returncode:
            return 2
        env = ' '.join(f'{k}={q(v)}' for k, v in cfg.get('env', {}).items())
        if labels:
            configure = ('EDF6_CONFIGURE_ONLY=1 cmd //d //c build.cmd "-DEDF6_GAME_DIR=$EDF6_DIR" '
                         '"-DEDF6_NATIVE_DLL=$EDF6_DIR/EDF.dll" > build/labels-configure.log 2>&1')
            run = (f'cd {q(wt)} && export {env} PYTHONIOENCODING=utf-8 && mkdir -p build && {configure} && '
                   f'python tools/test_domains.py --write && {configure}')
            rc = ssh(vm, run).returncode
            for rel in LABELS if rc == 0 else ():
                rc = rc or subprocess.run(['scp', '-q', *SSH_OPTS, f'{vm}:{wt}/{rel}',
                                           os.path.join(ROOT, *rel.split('/'))]).returncode
            print(f'remote_check: --write-labels exited {rc}', flush=True)
            return rc
        run = f'cd {q(wt)} && {env} PYTHONIOENCODING=utf-8 python tools/check.py {" ".join(q(a) for a in args)}'
        rc = ssh(vm, run).returncode
        local = os.path.join(ROOT, 'build', 'remote')
        os.makedirs(local, exist_ok=True)
        subprocess.run(['scp', '-q', *SSH_OPTS, f'{vm}:{wt}/build/check-*.log', local])
        print(f'remote_check: check.py exited {rc}; logs in {local}', flush=True)
        return rc
    finally:
        stop.set()
        ssh(host, f'{cfg["lease_cmd"]} release {shlex.quote(lease)}')


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
