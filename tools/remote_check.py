"""Run tools/check.py on the build machine instead of this one (2026-12-05: 「把测试和编译放到pve那边吧」).

  python tools/remote_check.py [check.py's options except --no-build]      e.g. --full, --no-selftest, --base REV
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
  3. Pushes the snapshot and the locally selected base under commit-specific refs. Holds one of four reusable worktrees.
     Runs check.py there with the configured environment (the game folders). Its output streams here.
  4. Except for help and dry runs, copies build/check-*.log to build/remote/<snapshot>-<date>-<time>-<hex>/.
     Missing logs turn success into exit 6.

--write-labels runs, in step 3, the configure check.py runs (build.cmd with EDF6_CONFIGURE_ONLY=1 and the game's -D),
tools/test_domains.py --write and the configure again, and copies tests/test_labels.json and cmake/test_labels.cmake
back into this worktree: test_domains reads the configured build (build/CTestTestfile.cmake, build.ninja), which a
worktree whose checks run there does not have here (a bare `cmake -S . -B build` here lists almost no ctest test and
writes labels without them).

The machine-specific part is kept out of the repository, in %APPDATA%/EDF6AllForces/remote-check.json:
  {"host_ssh": "root@<hypervisor>", "lease_cmd": "/usr/local/sbin/edf6-winvm",
   "ssh": "Administrator@<build vm>", "repo": "C:/w/edf6.git",
   "env": {"EDF6_DIR": "C:/game/EDF6", "EDF5_DIR": "...", "EDF41_DIR": "..."}}
The build machine's OpenSSH runs Git Bash as its shell (the commands below are POSIX sh), and has the toolchain
check.py needs (Visual Studio C++ tools, Python 3.12 and CI's packages, git, sccache).
Real-game tests (tools/gamequeue.py, tests/autopilot/drive.py, testrange/run_test.py) stay on the machine with the game.
"""
from __future__ import annotations

import json
import os
from pathlib import Path
import secrets
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录

from build_vm import CONFIG, ROOT, _git, hidden_files, leased, nested_repos, slot

LABELS = ('tests/test_labels.json', 'cmake/test_labels.cmake')
CHECK = 'python tools/check.py'
WRITE_LABELS = 'python tools/test_domains.py --write'


def snapshot() -> str:
    """One commit of the working tree as it is (tracked edits, untracked files not ignored); HEAD when clean."""
    head = _git('rev-parse', 'HEAD')
    index = _git('rev-parse', '--path-format=absolute', '--git-path', 'index')
    if os.path.exists(index + '.lock'):
        print('无法快照，存在 index.lock，其他 git 操作正在进行', file=sys.stderr)
        raise SystemExit(5)
    hidden = hidden_files()
    if hidden:
        print('无法快照，存在隐藏标志的文件：', *hidden, sep='\n', file=sys.stderr)
        raise SystemExit(2)
    with tempfile.TemporaryDirectory(dir=os.path.dirname(index)) as directory:
        tmp = os.path.join(directory, 'index')
        if os.path.exists(index):
            shutil.copyfile(index, tmp)
        env = dict(os.environ, GIT_INDEX_FILE=tmp)
        _git('add', '-A', env=env)
        tree = _git('write-tree', env=env)
    if _git('rev-parse', 'HEAD') != head or os.path.exists(index + '.lock'):
        print('快照期间 HEAD 改变或出现 index.lock，其他 git 操作正在进行', file=sys.stderr)
        raise SystemExit(5)
    nested = nested_repos(tree)
    if nested:
        print('无法快照，存在嵌套仓库：', *nested, sep='\n', file=sys.stderr)
        raise SystemExit(2)
    if tree == _git('rev-parse', f'{head}^{{tree}}'):
        return head
    return _git('commit-tree', tree, '-p', head, '-m', 'remote-check snapshot')


def run_here(labels: bool, argv: list[str]) -> int:
    """The job on this machine: what the build machine would have run, with this machine's game folders."""
    def local(command):
        return [sys.executable, *shlex.split(command)[1:]]

    if not labels:
        return subprocess.run([*local(CHECK), *argv], cwd=ROOT).returncode
    configure = ['cmd', '/d', '/c', os.path.join(ROOT, 'build.cmd')]
    env = dict(os.environ, EDF6_CONFIGURE_ONLY='1')
    os.makedirs(os.path.join(ROOT, 'build'), exist_ok=True)
    with open(os.path.join(ROOT, 'build', 'labels-configure.log'), 'w', encoding='utf-8') as log:
        steps = ((configure, log), (local(WRITE_LABELS), None), (configure, log))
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
            i += 1
            a = '--base=' + argv[i]
        if a.startswith('--base='):
            out += ['--base', _git('rev-parse', '--verify', a.split('=', 1)[1] + '^{commit}')]
        else:
            out.append(a)
        i += 1
    return out


def publish_labels(current, snap):
    # 同一工作树不支持两个会话同时运行 --write-labels。
    build = Path(ROOT) / 'build'
    build.mkdir(exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix='labels-', dir=build))
    current.fetch(LABELS, str(staging))
    files = [(staging / Path(rel).name, Path(ROOT) / rel) for rel in LABELS]
    if not all(src.is_file() for src, _ in files):
        raise RuntimeError(f'标签文件未取全，已保留在 {staging}')

    # Compare both blobs immediately before publishing. hash-object applies Git's checkout
    # line-ending policy and reads the actual files even if the index stat data still matches.
    entries = _git('ls-tree', snap, '--', *LABELS).splitlines()
    expected = {entry.split('\t')[1]: entry.split()[2] for entry in entries}
    paths = [rel for rel in LABELS if (Path(ROOT) / rel).is_file()]
    hashes = _git('hash-object', '--', *paths).splitlines() if paths else []
    if dict(zip(paths, hashes)) != expected or any(dest.is_symlink() or dest.is_dir() for _, dest in files):
        print(f'remote_check: 本机标签与快照不符，取回的标签保留在 {staging}', file=sys.stderr)
        return 5
    for src, dest in files:
        os.replace(src, dest)
    return 0


def write_labels(current, env, snap):
    configure = ('EDF6_CONFIGURE_ONLY=1 cmd //d //c build.cmd "-DEDF6_GAME_DIR=$EDF6_DIR" '
                 '"-DEDF6_NATIVE_DLL=$EDF6_DIR/EDF.dll" > build/labels-configure.log 2>&1')
    command = f'mkdir -p build && {configure} && {WRITE_LABELS} && {configure}'
    try:
        rc = current.run(command, env).returncode
        if not rc:
            rc = publish_labels(current, snap)
    finally:
        current.run(f'git checkout -- {shlex.join(LABELS)}', env, check=True)
    print(f'remote_check: --write-labels exited {rc}', flush=True)
    return rc


def check(current, env, args, snap):
    command = f'{CHECK} {shlex.join(args)}'
    if {'--dry-run', '-h', '--help'}.intersection(args):
        return current.run(command, env).returncode
    stamp = time.strftime('%Y%m%d-%H%M%S')
    archive = shlex.quote(f'build/old-logs/{stamp}-{current.token}')
    # Archive and start check under the same busy lock. Never collect after a failed move.
    rotate = ('shopt -s nullglob; set -- build/check-*.log; if [ "$#" -gt 0 ]; then mkdir -p build/old-logs && '
              f'mkdir {archive} && mv -- "$@" {archive}/ || exit 125; fi')
    rc = current.run(f'{rotate}; {command}', env).returncode
    if rc in (3, 5, 125, 255):  # busy, slot mismatch, archive failure or SSH failure before check
        return rc
    local = os.path.join(ROOT, 'build', 'remote', f'{snap[:10]}-{stamp}-{secrets.token_hex(2)}')
    try:
        listing = current.run('ls -1 build/check-*.log', env, capture_output=True, text=True)
        logs = listing.stdout.splitlines()
        if listing.returncode or not logs:
            raise RuntimeError(listing.stderr or '未找到日志')
        os.makedirs(local, exist_ok=False)
        current.fetch(logs, local)
    except (OSError, RuntimeError, SystemExit) as exc:
        print(f'remote_check: 日志没取回 ({exc})，check.py 退出码 {rc}', file=sys.stderr)
        return rc or 6
    print(f'remote_check: check.py exited {rc}; logs in {local}', flush=True)
    return rc


def main(argv: list[str]) -> int:
    if not os.path.exists(CONFIG):
        print(f'remote_check: no {CONFIG} (see this script\'s docstring)', file=sys.stderr)
        return 2
    with open(CONFIG, encoding='utf-8') as f:
        cfg = json.load(f)
    name = os.path.basename(ROOT)
    labels = '--write-labels' in argv
    args = check_args([a for a in argv if a != '--write-labels'])
    if labels and args:
        print('remote_check: --write-labels takes no other option', file=sys.stderr)
        return 2
    with leased(cfg, name) as acquired:
        if acquired is None:
            print('remote_check: the build machine is not free; running on this machine', flush=True)
            return run_here(labels, args)
        if '--no-build' in args:
            print('remote_check: 远端槽位的 build/ 可能来自其他提交，不能使用 --no-build', file=sys.stderr)
            return 2
        if args and args[-1] == '--base':
            print('remote_check: --base 需要指定提交', file=sys.stderr)
            return 2
        snap = snapshot()
        base = None
        if '--base' in args:
            base = args[args.index('--base') + 1]
        elif not labels and '--full' not in args:
            try:
                base = _git('merge-base', snap, 'origin/main')
            except subprocess.CalledProcessError as exc:
                if exc.returncode not in (1, 128):  # unrelated histories or missing origin/main
                    raise
                args.append('--full')
                reason = (exc.stderr or '').strip() or '快照与本机 origin/main 无共同祖先'
                print(f'remote_check: {reason}，改用 --full', file=sys.stderr)
            else:
                args.extend(['--base', base])
        print(f'remote_check: snapshot {snap[:10]} of {name}', flush=True)
        env = dict(cfg.get('env', {}), PYTHONIOENCODING='utf-8')
        with slot(cfg, name, snap, base=base) as current:
            return write_labels(current, env, snap) if labels else check(current, env, args, snap)


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
