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
_JOB = None


def die_together():
    """Keep the sole job handle here. Even a killed holder must not leave git writing in the slot."""
    global _JOB
    if os.name != 'nt':
        os.setpgrp()
        return
    # hold runs from git show before there is a checkout to import from.
    import ctypes
    from ctypes import wintypes

    class Basic(ctypes.Structure):
        _fields_ = [('PerProcessUserTimeLimit', ctypes.c_int64), ('PerJobUserTimeLimit', ctypes.c_int64),
                    ('LimitFlags', wintypes.DWORD), ('MinimumWorkingSetSize', ctypes.c_size_t),
                    ('MaximumWorkingSetSize', ctypes.c_size_t), ('ActiveProcessLimit', wintypes.DWORD),
                    ('Affinity', ctypes.c_size_t), ('PriorityClass', wintypes.DWORD), ('SchedulingClass', wintypes.DWORD)]

    class Extended(ctypes.Structure):
        _fields_ = [('BasicLimitInformation', Basic), ('IoInfo', ctypes.c_uint64 * 6),
                    ('ProcessMemoryLimit', ctypes.c_size_t), ('JobMemoryLimit', ctypes.c_size_t),
                    ('PeakProcessMemoryUsed', ctypes.c_size_t), ('PeakJobMemoryUsed', ctypes.c_size_t)]

    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.CreateJobObjectW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR]
    kernel.CreateJobObjectW.restype = wintypes.HANDLE
    kernel.SetInformationJobObject.argtypes = [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD]
    kernel.AssignProcessToJobObject.argtypes = [wintypes.HANDLE, wintypes.HANDLE]
    kernel.GetCurrentProcess.restype = wintypes.HANDLE
    _JOB = kernel.CreateJobObjectW(None, None)
    if not _JOB:
        raise ctypes.WinError(ctypes.get_last_error())
    info = Extended()
    info.BasicLimitInformation.LimitFlags = 0x2000  # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
    if not kernel.SetInformationJobObject(_JOB, 9, ctypes.byref(info), ctypes.sizeof(info)):
        raise ctypes.WinError(ctypes.get_last_error())
    if not kernel.AssignProcessToJobObject(_JOB, kernel.GetCurrentProcess()):
        raise ctypes.WinError(ctypes.get_last_error())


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


def stash(path, previous):
    # All slots share refs/stash and its reflog. Keep the same lock file across jobs.
    with (path.parent / 'stash.lock').open('a+b') as guard:
        if not wait_lock(guard.fileno(), timeout=60):
            raise ValueError('等待 stash.lock 超时')
        message = f'vm_slot {time.time_ns()}-{path.name} {previous}'.rstrip()
        git(path, 'stash', 'push', '--include-untracked', '-m', message)
        saved = git(path, 'reflog', 'show', '--format=%H', '--fixed-strings',
                    f'--grep-reflog={message}', '-1', 'refs/stash')
        if not saved or saved != git(path, 'rev-parse', 'refs/stash^{commit}'):
            raise ValueError('无法确认本次 stash')
        print(f'{path}: stash {saved}', file=sys.stderr)


def preserve_registration(repo, path):
    # worktree add can register the path in the bare repo before writing the slot's .git.
    # Git refuses to add the same path again even after the incomplete directory was moved.
    records = repo / 'worktrees'
    if not records.exists():
        return
    plain(records)
    # Git uses the worktree basename, with a numeric suffix on collisions.
    for pointer in records.glob(f'{path.name}*/gitdir'):
        plain(pointer.parent)
        plain(pointer)
        target = pointer.parent / pointer.read_text(encoding='utf-8').rstrip('\n')
        if Path(os.path.normpath(target)) == path / '.git':
            saved = pointer.parent.rename(path.with_name(f'{path.name}.gitdir-{time.time_ns()}'))
            print(f'{path}: 保留未完成的工作树登记 {saved}', file=sys.stderr)


def prepare_tree(path, repo, snap, autocrlf, previous):
    status = ('status', '--porcelain', '--untracked-files=all')
    config = ('-c', f'core.autocrlf={autocrlf}')
    try:
        plain(path)
        plain(path / '.git')
    except FileNotFoundError:
        if path.is_dir():
            broken = path.rename(path.with_name(f'{path.name}.broken-{time.time_ns()}'))
            print(f'{path}: 保留未完成的目录 {broken}', file=sys.stderr)
        preserve_registration(repo, path)
        git(repo, *config, 'worktree', 'add', '--detach', path, snap)
    common = git(path, 'rev-parse', '--path-format=absolute', '--git-common-dir')
    if not repo.samefile(common):
        raise ValueError(f'仓库不符 {common}')
    # Both locks are held and the previous holder's git dies with its job.
    for name in ('index.lock', 'HEAD.lock'):
        old = path / git(path, 'rev-parse', '--git-path', name)
        if old.exists():
            stale = old.rename(old.with_name(f'{name}.stale-{time.time_ns()}'))
            print(f'{path}: 保留旧锁 {stale}', file=sys.stderr)
    if git(path, *status):
        stash(path, previous)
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
    die_together()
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


def bash_executable():
    """Use Git for Windows' shell, even when System32 contains the WSL launcher."""
    if os.name != 'nt':
        return 'bash'
    # Git reports <root>/mingw64/libexec/git-core (or <root>/libexec/git-core).
    # The Git Bash wrapper sets up the same path translations as our SSH shell.
    core = Path(git('.', '--exec-path'))
    if core.is_absolute() and core.name == 'git-core' and core.parent.name == 'libexec':
        prefix = core.parent.parent
        for root in (prefix, prefix.parent):
            shell = root / 'bin' / 'bash.exe'
            if shell.is_file():
                return str(shell)
    raise FileNotFoundError(f'Git Bash not found for git --exec-path {core}')


def run(path, token, command):
    die_together()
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
        return subprocess.run([bash_executable(), '-c', command], cwd=path).returncode


if __name__ == '__main__':
    if len(sys.argv) == 6 and sys.argv[1] == 'hold':
        sys.exit(hold(*sys.argv[2:]))
    if len(sys.argv) == 6 and sys.argv[1] == 'run' and sys.argv[4] == '--':
        sys.exit(run(sys.argv[2], sys.argv[3], sys.argv[5]))
    sys.exit('hold NAME SNAP REPO AUTOCRLF | run SLOTPATH TOKEN -- COMMAND')
