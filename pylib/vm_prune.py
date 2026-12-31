"""Frees the build VM's disk: the worktrees earlier checks left there (tools/remote_check.py, tools/combat_remote.py).

  python - KEEP WORKTREES < pylib/vm_prune.py      on the VM (build_vm.prune sends it), before each run checks out its own

Every session's worktree got a directory there and nothing took one away: 26 of them filled the 160 GB disk and the
linker failed on it (LNK1108, 2026-12-31). A worktree there is a checkout of a commit the VM's repository keeps
(refs/heads/rc/...) and its build output: the next check of it makes it again. So one goes when it was last used
STALE_DAYS ago, and, while less than FREE_GB is free, the longest unused first. Never one that
  - is KEEP (this run's), or was used in the last BUSY_HOURS, or has its <name>.busy beside it (a combat run's lock);
  - has edits of its own (git status) but the generated test labels, which --write-labels rewrites: someone worked in
    it, and nothing else holds that. It is named in the output instead.
"""
from __future__ import annotations

import os
import shutil
import stat
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

STALE_DAYS, BUSY_HOURS, FREE_GB = 3, 6, 40
GENERATED = {'tests/test_labels.json', 'cmake/test_labels.cmake'}


def _git(tree: str, *args: str) -> str | None:
    done = subprocess.run(['git', '-C', tree, *args], capture_output=True, text=True, encoding='utf-8', errors='replace')
    return done.stdout if done.returncode == 0 else None


def edits(tree: str) -> list[str] | None:
    """The files changed or added in `tree` by hand; None when git cannot tell."""
    out = _git(tree, 'status', '--porcelain', '-z', '--untracked-files=all', '--no-renames')
    return None if out is None else [e[3:] for e in out.split('\0') if e and e[3:] not in GENERATED]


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
    shutil.rmtree(('\\\\?\\' if os.name == 'nt' else '') + os.path.abspath(tree), onexc=_writable)


def prune(root: str, keep: str, now: float | None = None, free: float | None = None) -> list[str]:
    root = os.path.realpath(root)

    def blocked(path: str) -> str | None:
        if os.path.exists(path + '.busy'):
            return 'a run holds it (.busy)'
        mine = edits(path)
        if mine is None:
            return 'git cannot read it'
        return f'{len(mine)} edits of its own, e.g. {mine[0]}' if mine else None

    # A worktree's .git is a file. Whatever else lies here was not made by a check.
    trees = [e.path for e in os.scandir(root)
             if e.is_dir(follow_symlinks=False) and e.name != keep and os.path.isfile(os.path.join(e.path, '.git'))]
    with ThreadPoolExecutor(8) as pool:
        used = list(zip(trees, pool.map(last_use, trees)))
        before = shutil.disk_usage(root).free if free is None else free
        gone = choose(used, time.time() if now is None else now, before, _size, blocked)
        repo = _git(gone[0], 'rev-parse', '--path-format=absolute', '--git-common-dir') if gone else None
        list(pool.map(delete, gone))
    if repo:
        _git(repo.strip(), 'worktree', 'prune')
    if gone:
        print(f'vm_prune: removed {len(gone)} worktrees ({", ".join(map(os.path.basename, gone))}); '
              f'{shutil.disk_usage(root).free / 2**30:.0f} GB free', flush=True)
    return gone


if __name__ == '__main__':
    prune(sys.argv[2], sys.argv[1])
