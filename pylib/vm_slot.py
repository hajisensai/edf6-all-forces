"""Build VM entry point. hold runs from git show, run from the selected worktree."""
from __future__ import annotations

import errno
import json
import os
from pathlib import Path
import secrets
import shutil
import stat
import subprocess
import sys
import tempfile
import time

README = '这里的目录由脚本轮流使用，会被切换到别的提交。不要在这里保存东西。\n'
MIN_FREE = 15 * 1024**3


def lock(fd):
    """Lock byte zero (Windows) or the file (Unix) until close, without waiting."""
    try:
        if os.name == 'nt':
            import msvcrt
            os.lseek(fd, 0, os.SEEK_SET)
            msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        return True
    except OSError as exc:
        if exc.errno not in (errno.EACCES, errno.EAGAIN, errno.EDEADLK):
            raise
        return False


def wait_lock(fd, timeout=60):
    end = time.monotonic() + timeout
    while not lock(fd):
        left = end - time.monotonic()
        if left <= 0:
            return False
        time.sleep(min(left, 0.2))
    return True


def plain(path):
    info = path.lstat()
    if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        raise ValueError(f'链接或重解析点 {path}')


def git(path, *args):
    result = subprocess.run(['git', '-C', path, *args], capture_output=True, encoding='utf-8', errors='replace')
    # status may succeed despite being unable to enumerate part of the tree.
    if result.returncode or (args[0] == 'status' and result.stderr):
        raise ValueError(f'git {args[0]}: {result.stderr.strip() or result.returncode}')
    return result.stdout.rstrip('\n')


def prepare_tree(path, repo, snap, autocrlf, previous):
    status = ('status', '--porcelain', '--untracked-files=all')
    config = ('-c', f'core.autocrlf={autocrlf}')
    try:
        plain(path)
    except FileNotFoundError:
        git(repo, *config, 'worktree', 'add', '--detach', path, snap)
    else:
        plain(path / '.git')
        common = git(path, 'rev-parse', '--path-format=absolute', '--git-common-dir')
        if not repo.samefile(common):
            raise ValueError(f'仓库不符 {common}')
    if git(path, *status):
        # refs/stash is shared by all four slots. Identify our entry even if another slot stashes too.
        message = f'vm_slot {time.time_ns()}-{path.name} {previous}'.rstrip()
        git(path, 'stash', 'push', '--include-untracked', '-m', message)
        saved = git(path, 'reflog', 'show', '--format=%H', '--fixed-strings',
                    f'--grep-reflog={message}', '-1', 'refs/stash')
        if not saved:
            raise ValueError('未找到本次 stash')
        print(f'{path}: stash {saved}', file=sys.stderr)
    git(path, *config, 'checkout', '-q', '--detach', '--no-overwrite-ignore', snap)
    if git(path, 'rev-parse', 'HEAD') != snap or git(path, *status):
        raise ValueError('检出后 HEAD 或工作区不符')


def metadata(path):
    try:
        data = json.loads(path.with_suffix('.json').read_text(encoding='utf-8'))
    except FileNotFoundError:
        return {}
    if not isinstance(data, dict) or not isinstance(data.get('used'), (int, float)):
        raise ValueError('槽位记录无效')
    return data


def record(path, name, snap):
    token = secrets.token_hex(16)
    with tempfile.NamedTemporaryFile('w', dir=path.parent, encoding='utf-8', delete=False) as tmp:
        json.dump(dict(name=name, token=token, snap=snap, used=time.time()), tmp)
        tmp.flush()
        os.fsync(tmp.fileno())
    os.replace(tmp.name, path.with_suffix('.json'))
    return token


def candidates(root, name):
    order = []
    for i in range(1, 5):
        path = root / f's{i}'
        try:
            data = metadata(path)
        except (OSError, ValueError) as exc:
            print(f'{path}: 无法读取使用顺序，将在加锁后核对: {exc}', file=sys.stderr)
            data = {}
        order.append((data.get('name') != name, data.get('used', 0), path))
    return [path for _, _, path in sorted(order)]


def enough_space(root):
    free = shutil.disk_usage(root).free
    if free < MIN_FREE:
        print(f'构建机磁盘仅剩 {free} 字节，至少需要 15 GiB', file=sys.stderr)
        return False
    return True


def hold(name, snap, repo, autocrlf):
    repo = Path(repo).absolute()
    root = repo.parent / 'slots'
    if not enough_space(repo):
        return 4
    root.mkdir(exist_ok=True)
    plain(root)
    readme = root / 'README.txt'
    try:
        with readme.open('x', encoding='utf-8') as file:
            file.write(README)
    except FileExistsError:
        plain(readme)
    failure = 3
    for path in candidates(root, name):
        # The lock files stay in place. Only closing the handles releases ownership.
        with path.with_suffix('.session').open('a+b') as session:
            if not lock(session.fileno()):
                continue
            with path.with_suffix('.busy').open('a+b') as busy:
                if not lock(busy.fileno()):
                    continue
                failure = 4
                try:
                    previous = metadata(path).get('name', '')
                    prepare_tree(path, repo, snap, autocrlf, previous)
                    if not enough_space(root):
                        return 4
                    token = record(path, name, snap)
                except (OSError, ValueError) as exc:
                    print(f'跳过 {path}: {exc}', file=sys.stderr)
                    continue
            print(json.dumps(dict(path=path.as_posix(), token=token)), flush=True)
            while sys.stdin.buffer.read(8192):
                pass
            return 0
    return failure


def run(path, token, command):
    # This entry point is executed as <slot>/pylib/vm_slot.py, alongside checklock.
    import checklock
    checklock.children_die_with_me()
    path = Path(path)
    with path.with_suffix('.busy').open('a+b') as busy:
        if not wait_lock(busy.fileno()):
            return 3
        try:
            data = metadata(path)
            if data.get('token') != token or git(path, 'rev-parse', 'HEAD') != data.get('snap'):
                return 5
        except (OSError, ValueError) as exc:
            print(f'槽位核对失败 {path}: {exc}', file=sys.stderr)
            return 5
        return subprocess.run(['bash', '-c', command], cwd=path).returncode


if __name__ == '__main__':
    if len(sys.argv) == 6 and sys.argv[1] == 'hold':
        sys.exit(hold(*sys.argv[2:]))
    if len(sys.argv) == 6 and sys.argv[1] == 'run' and sys.argv[4] == '--':
        sys.exit(run(sys.argv[2], sys.argv[3], sys.argv[5]))
    sys.exit('hold NAME SNAP REPO AUTOCRLF | run SLOTPATH TOKEN -- COMMAND')
