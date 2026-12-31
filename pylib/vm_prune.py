"""Frees the build VM's disk: the worktrees earlier checks left there (tools/remote_check.py, tools/combat_remote.py).

  python - KEEP WORKTREES REPO < pylib/vm_prune.py      on the VM (build_vm.prune sends it)

Every session's worktree got a directory there and nothing took one away: 26 of them filled the 160 GB disk and the
linker failed on it (LNK1108, 2026-12-31). A worktree there is a checkout of a commit the VM's repository keeps
(refs/heads/rc/...) and its build output: the next check of it makes it again. So one goes when it was last used
STALE_DAYS ago, and, while less than FREE_GB is free, the longest unused first. Never one that
  - is KEEP (this run's), or was used in the last BUSY_HOURS, or has a live <name>.busy beside it;
  - has edits of its own (git status) but the generated test labels, which --write-labels rewrites: someone worked in
    it, and nothing else holds that. It is named in the output instead.
"""
from __future__ import annotations

import errno
import os
import re
import shutil
import stat
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

STALE_DAYS, BUSY_HOURS, FREE_GB = 3, 6, 40
GENERATED = {'tests/test_labels.json', 'cmake/test_labels.cmake'}
BUSY_SECONDS = 24 * 3600
PRUNING = re.compile(r'(.+)\.pruning-\d+\Z')


def _git(tree: str, *args: str) -> str | None:
    # A status refresh must not move the index timestamp we use as a sign of activity.
    done = subprocess.run(['git', '--no-optional-locks', '-C', tree, *args], capture_output=True)
    return done.stdout.decode('utf-8', 'surrogateescape') if done.returncode == 0 else None


def _link(info: os.stat_result) -> bool:
    return stat.S_ISLNK(info.st_mode) or bool(getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT)


def check_root(root: str) -> str:
    if not root or not os.path.isabs(root) or (os.name == 'nt' and not os.path.splitdrive(root)[0]):
        raise ValueError(f'expected an absolute worktrees directory, got {root!r}')
    path = os.path.normpath(root)
    if os.path.dirname(path) == path:
        raise ValueError(f'refusing a filesystem root: {root!r}')
    info = os.lstat(path)  # inspect the junction itself, before resolving anything
    if _link(info) or not stat.S_ISDIR(info.st_mode):
        raise ValueError(f'not a plain directory (link or reparse point): {root!r}')
    return path


def _key(path: str) -> str:
    return os.path.realpath(path).casefold()


def common_dir(repo: str) -> str:
    common = _git(repo, 'rev-parse', '--path-format=absolute', '--git-common-dir')
    if not common or _key(common.rstrip('\n')) not in {_key(repo), _key(os.path.join(repo, '.git'))}:
        raise ValueError(f'bad configured repository: {repo!r}')
    return common.rstrip('\n')


def ownership(tree: str, original: str, repo: str) -> str | None:
    """A moved checkout still points at its gitdir, whose backlink names the original path."""
    if _link(os.lstat(tree)) or not os.path.isfile(os.path.join(tree, '.git')):
        return 'not a plain linked worktree'
    paths = _git(tree, 'rev-parse', '--path-format=absolute', '--git-common-dir', '--git-dir')
    if not paths or len(parts := paths.splitlines()) != 2 or _key(parts[0]) != _key(repo):
        return 'different or unreadable repository'
    with open(os.path.join(parts[1], 'gitdir'), encoding='utf-8') as f:
        if _key(f.read().rstrip('\n')) != _key(os.path.join(original, '.git')):
            return 'gitdir points to another worktree'
    listing = _git(repo, 'worktree', 'list', '--porcelain', '-z')
    for record in (listing or '').split('\0\0'):
        path, *flags = record.split('\0')
        if path.startswith('worktree ') and _key(path[9:]) == _key(original):
            if any(flag.split(' ', 1)[0] == 'locked' for flag in flags):
                return 'locked worktree'
            return None
    return 'not registered in the configured repository'


def edits(tree: str) -> list[str] | None:
    """Local edits and a summary of unique ignored files, or None when git cannot tell."""
    out = _git(tree, 'status', '--porcelain', '-z', '--ignored', '--untracked-files=all', '--no-renames')
    if out is None:
        return None
    changed, ignored = [], []
    for entry in out.split('\0'):
        path = entry[3:]
        if not entry or path in GENERATED:
            continue
        if entry.startswith('!! ') and (path.startswith('build/') or '__pycache__' in path.split('/')[:-1]
                                       or path.endswith('.pyc')):
            continue
        if entry.startswith('!! '):
            ignored.append(path)
        else:
            changed.append(path)
    if ignored:
        size = sum(os.lstat(os.path.join(tree, path)).st_size for path in ignored)
        changed.insert(0, f'{len(ignored)} ignored files ({size} bytes), e.g. {ignored[0]}')
    return changed


def last_use(tree: str) -> float:
    """When a check last touched it: the checkout (the index), the build's and the tests' logs."""
    marks = [tree, *(os.path.join(tree, 'build', n) for n in ('', '.ninja_log', 'Testing', 'check-build.log', 'check-ctest.log'))]
    index = _git(tree, 'rev-parse', '--git-path', 'index')
    if index:
        marks.append(os.path.join(tree, index.strip()))
    return max(os.path.getmtime(m) for m in marks if os.path.exists(m))


def choose(trees: list[tuple[str, float]], now: float, free: float, size, blocked) -> list[str]:
    """Which of `trees` (path, last use) go. `size(path)`: its bytes, asked only while space is short; `blocked(path)`:
    why it must stay, or None."""
    out = []
    for path, used in sorted(trees, key=lambda t: t[1]):
        age = now - used
        if age < BUSY_HOURS * 3600 or (age < STALE_DAYS * 86400 and free >= FREE_GB * 2**30):
            continue
        why = blocked(path)
        if why:
            print(f'vm_prune: kept {os.path.basename(path)}: {why}', flush=True)
            continue
        out.append(path)
        free += size(path)
    return out


def _size(tree: str) -> int:
    return sum(os.lstat(os.path.join(at, f)).st_size for at, _, files in os.walk(tree) for f in files)


def _writable(remove, path, _error) -> None:
    os.chmod(path, stat.S_IWRITE)   # git's objects and some copied files are read-only
    remove(path)


def delete(tree: str) -> None:
    path = os.path.abspath(tree)
    if os.name == 'nt' and not path.startswith('\\\\?\\'):
        path = '\\\\?\\UNC\\' + path[2:] if path.startswith('\\\\') else '\\\\?\\' + path
    shutil.rmtree(path, onexc=_writable)


def busy(path: str, now: float) -> bool:
    try:
        info = os.lstat(path + '.busy')
    except FileNotFoundError:
        return False
    return _link(info) or now - info.st_mtime < BUSY_SECONDS


def release(path: str, token: str) -> None:
    marker = path + '.busy'
    # A job surviving its 24 h lease must never release the next job's lock.
    os.unlink(os.path.join(marker, 'owner-' + token))
    os.rmdir(marker)


def acquire(path: str, token: str, repo: str) -> None:
    marker = path + '.busy'
    try:
        if os.path.lexists(marker):
            if busy(path, time.time()):
                sys.exit(3)
            # Check age again after reading the owner. A concurrent replacement has a new token.
            owners = os.listdir(marker)
            if busy(path, time.time()):
                sys.exit(3)
            for name in owners:
                if re.fullmatch('owner-[0-9a-f]{32}', name):
                    os.unlink(os.path.join(marker, name))
            os.rmdir(marker)
        os.mkdir(marker)
    except FileExistsError:
        sys.exit(3)
    try:
        with open(os.path.join(marker, 'owner-' + token), 'x'):
            pass
    except OSError:
        os.rmdir(marker)
        raise
    try:
        if os.path.lexists(path):
            if why := ownership(path, path, common_dir(repo)):
                raise ValueError(f'{path}: {why}')
        elif any(m and m[1].casefold() == os.path.basename(path).casefold()
                 for m in map(PRUNING.fullmatch, os.listdir(os.path.dirname(path)))):
            raise ValueError(f'{path}: removal in progress or interrupted')
    except BaseException:
        release(path, token)
        raise


def prune(root: str, keep: str, repo: str, now: float | None = None, free: float | None = None) -> list[str]:
    root = check_root(root)
    repo = common_dir(repo)
    # Otherwise a second cleaner can mistake an in-progress rename for a crashed cleaner's
    # leftover, or prune the gitdir before rollback. The OS releases this lock even on a crash.
    with open(os.path.join(repo, 'vm-prune.lock'), 'a+b') as lock:
        try:
            if os.name == 'nt':
                import msvcrt
                msvcrt.locking(lock.fileno(), msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError as error:
            if error.errno not in (errno.EACCES, errno.EAGAIN):
                raise
            print('vm_prune: another cleaner is active', flush=True)
            return []
        return _prune(root, keep, repo, now, free)


def _prune(root: str, keep: str, repo: str, now: float | None, free: float | None) -> list[str]:
    original = {}

    def clock() -> float:
        return time.time() if now is None else now

    def blocked(candidate: str, moved: str | None = None) -> str | None:
        path, source = moved or candidate, original[candidate]
        try:
            if busy(source, clock()):
                return 'a run holds it (.busy)'
            if why := ownership(path, source, repo):
                return why
            mine = edits(path)
            if mine is None:
                return 'git cannot read it'
            if mine:
                return f'local changes: {mine[0]}'
            if moved and last_use(path) != times[candidate]:
                return 'last use changed'
            if path != source and os.path.lexists(source):
                return 'original path reused'
        except OSError as error:
            return str(error)
        return None

    def remove(path: str) -> str | None:
        source = original[path]
        moved = source + f'.pruning-{os.getpid()}'
        if path == source:
            try:
                if os.path.lexists(moved):
                    raise FileExistsError(moved)
                os.rename(source, moved)
            except OSError as error:
                print(f'vm_prune: kept {source}: rename failed: {error}', flush=True)
                return None
        else:
            moved = path
        if why := blocked(path, moved):
            print(f'vm_prune: kept {source}: {why}', flush=True)
            if path == source and not os.path.lexists(source):
                os.rename(moved, source)
            return None
        delete(moved)
        return source

    for e in os.scandir(root):
        if not e.is_dir(follow_symlinks=False) or _link(e.stat(follow_symlinks=False)):
            continue
        match = PRUNING.fullmatch(e.name)
        name = match[1] if match else e.name
        if (match or name.casefold() != keep.casefold()) and os.path.isfile(os.path.join(e.path, '.git')):
            original[e.path] = os.path.join(root, name)
    with ThreadPoolExecutor(min(8, max(1, (os.cpu_count() or 1) // 2))) as pool:
        times = dict(zip(original, pool.map(last_use, original)))
        before = shutil.disk_usage(root).free if free is None else free
        # A previously interrupted removal already passed the age threshold.
        ages = [(p, t if p == original[p] else 0) for p, t in times.items()]
        selected = choose(ages, clock(), before, _size, blocked)
        gone = [p for p in pool.map(remove, selected) if p]
    if gone or not os.path.lexists(os.path.join(root, keep)):
        # Also clear a missing checkout's stale registration before worktree add. A parked
        # checkout's backlink names its missing original, so defer pruning if any remain.
        if not any(map(PRUNING.fullmatch, os.listdir(root))):
            if _git(repo, 'worktree', 'prune') is None:
                raise RuntimeError('git worktree prune failed')
    if gone:
        print(f'vm_prune: removed {len(gone)} worktrees ({", ".join(map(os.path.basename, gone))}); '
              f'{shutil.disk_usage(root).free / 2**30:.0f} GB free', flush=True)
    return gone


def main(keep: str, root: str, repo: str, action: str = 'prune', token: str = '') -> None:
    if action == 'prune':
        prune(root, keep, repo)
        return
    root = check_root(root)
    if not re.fullmatch('[0-9a-f]{32}', token) or not keep or keep in ('.', '..') or os.path.basename(keep) != keep:
        raise ValueError('invalid worktree lock')
    if action == 'acquire':
        acquire(os.path.join(root, keep), token, repo)
    elif action == 'release':
        release(os.path.join(root, keep), token)
    else:
        raise ValueError(action)


if __name__ == '__main__':
    try:
        main(*sys.argv[1:])
    except (ValueError, OSError, RuntimeError) as error:
        sys.exit(f'vm_prune: {error}')
