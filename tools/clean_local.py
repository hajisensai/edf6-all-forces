"""Free the disk this repository's worktrees fill on the development machine.

Since 2026-12-05 builds and tests run on the PVE build machine (tools/remote_check.py), so a worktree's local `build/`
is only output that `build.cmd` makes again; left alone they reached 140 GB (2026-12-09: one `build/` held two full
copies of the game, 93 GB, from an install acceptance run). This tool:

- deletes the `build/` of every registered worktree idle for `--build-days` (default 3) days;
- removes (`git worktree remove`, then `git branch -d`) a worktree whose HEAD is already in origin/main, that has no
  uncommitted or untracked file and has been idle for `--worktree-days` (default 3) days;
- runs `git worktree prune` for worktrees whose folder is gone;
- reports, without touching them, folders next to the worktrees that git does not know (old clones, copied trees) and
  full copies of the game (a folder holding EDF6.exe) outside the real game folder: those are someone's data.

The main worktree's own files, the Claude app's worktrees (`.claude/worktrees/`, the app reaps those itself) and the
worktree this runs in are never removed. "Idle" is the newest of the worktree's index, its HEAD log, its dirty files
and its build's `.ninja_log`: a check or a build still running keeps them fresh.

    python tools/clean_local.py            # report what would go
    python tools/clean_local.py --apply    # delete it

tools/remote_check.py runs `--apply` after every remote check, so merged and idle worktrees do not pile up.
"""
import argparse
import os
import shutil
import stat
import subprocess
import sys
import time

import _paths

ROOT = _paths.ROOT
DAY = 86400


def git(*args: str, cwd: str = ROOT, check: bool = True) -> str:
    r = subprocess.run(['git', '-c', 'safe.directory=*', *args], cwd=cwd, capture_output=True, text=True,
                       encoding='utf-8', errors='replace')
    if check and r.returncode:
        raise RuntimeError(f'git {" ".join(args)} ({cwd}): {r.stderr.strip()}')
    return r.stdout


def worktrees() -> list[dict]:
    """`git worktree list --porcelain` as dicts (path, head, branch, prunable); the first one is the main worktree."""
    out, cur = [], None
    for line in git('worktree', 'list', '--porcelain').splitlines():
        if line.startswith('worktree '):
            cur = {'path': os.path.normpath(line[9:]), 'branch': None, 'prunable': False}
            out.append(cur)
        elif line.startswith('HEAD '):
            cur['head'] = line[5:]
        elif line.startswith('branch refs/heads/'):
            cur['branch'] = line[18:]
        elif line.startswith('prunable'):
            cur['prunable'] = True
    return out


def mtime(path: str) -> float:
    try:
        return os.stat(path).st_mtime
    except OSError:
        return 0.0


def last_active(wt: str) -> float:
    gitdir = git('rev-parse', '--absolute-git-dir', cwd=wt).strip()
    times = [mtime(os.path.join(gitdir, n)) for n in ('index', 'HEAD', os.path.join('logs', 'HEAD'))]
    times.append(mtime(os.path.join(wt, 'build', '.ninja_log')))
    times.append(mtime(os.path.join(wt, 'build')))
    for line in git('status', '--porcelain', '--untracked-files=normal', cwd=wt).splitlines():
        times.append(mtime(os.path.join(wt, line[3:].strip('"').split(' -> ')[-1])))
    return max(times)


def inside(path: str, parent: str) -> bool:
    path, parent = os.path.normcase(os.path.abspath(path)), os.path.normcase(os.path.abspath(parent))
    return path == parent or path.startswith(parent.rstrip(os.sep) + os.sep)


def _writable(func, path, _exc):
    os.chmod(path, stat.S_IWRITE)   # read-only files (.git objects, installer outputs) stop rmtree on Windows
    func(path)


def remove(path: str) -> str | None:
    """Delete the folder `path`; return why it could not be deleted entirely, or None. A test that denied itself
    access to a file (ACL) leaves that file behind: takeown it in an elevated shell."""
    try:
        if sys.version_info >= (3, 12):
            shutil.rmtree(path, onexc=_writable)
        else:
            shutil.rmtree(path, onerror=_writable)
    except OSError as e:
        return f'{e.__class__.__name__}: {e}'
    return None


def lost_worktree(folder: str, common: str) -> bool:
    """`folder` was a worktree of this repository (its .git file names a gitdir under `common`) whose gitdir is gone.
    The worktrees of other repositories (edf6_directnet, edf6-vanilla-re) also sit in D:\\APP as edf6-wt-*."""
    try:
        with open(os.path.join(folder, '.git'), encoding='utf-8') as f:
            line = f.read().strip()
    except OSError:
        return False
    if not line.startswith('gitdir:'):
        return False
    gitdir = line[7:].strip()
    gitdir = gitdir if os.path.isabs(gitdir) else os.path.join(folder, gitdir)
    return inside(gitdir, common) and not os.path.isdir(gitdir)


def same_repo(url: str, origin: str, main_wt: str) -> bool:
    """A clone's origin `url` is this repository: the same remote, or the main worktree cloned from disk."""
    if not url:
        return False
    if os.path.isdir(url):
        return os.path.normcase(os.path.abspath(url)) == os.path.normcase(os.path.abspath(main_wt))
    return url.rstrip('/').removesuffix('.git') == origin.rstrip('/').removesuffix('.git')


def neighbours(wts: list[dict], main_wt: str, app_dir: str) -> list[str]:
    """Folders where this repository's worktrees live: every entry next to the main worktree, and the edf6* entries
    next to any other worktree (D:\\APP also holds unrelated projects)."""
    out = set()
    home = os.path.dirname(main_wt)
    for parent in {home} | {os.path.dirname(w['path']) for w in wts if not inside(w['path'], app_dir)}:
        for n in os.listdir(parent):
            p = os.path.join(parent, n)
            if os.path.isdir(p) and (parent == home or n.lower().startswith('edf6')):
                out.add(p)
    return sorted(out)


def game_copies(top: str, depth: int, real: str | None) -> list[str]:
    """Folders under `top` (at most `depth` levels down) that hold EDF6.exe, other than the real game folder."""
    found = []
    for cur, dirs, files in os.walk(top):
        if cur[len(top):].count(os.sep) >= depth:
            dirs[:] = []
        # .local-install-backups: make_share.py's backups of the game's small top-level files, pruned by it
        dirs[:] = [d for d in dirs if d not in ('.git', 'node_modules', '__pycache__', '.local-install-backups')]
        if 'EDF6.exe' in files and not (real and os.path.normcase(cur) == os.path.normcase(real)):
            found.append(cur)
            dirs[:] = []
    return found


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--apply', action='store_true', help='delete; without it only report')
    ap.add_argument('--build-days', type=float, default=3, help='delete build/ of worktrees idle this long')
    ap.add_argument('--worktree-days', type=float, default=3, help='remove merged clean worktrees idle this long')
    ap.add_argument('--no-worktrees', action='store_true', help='only build/ folders: remove no worktree')
    args = ap.parse_args(argv)
    verb = 'delete' if args.apply else 'would delete'
    now, here = time.time(), os.getcwd()
    git('fetch', '-q', 'origin', 'main', check=False)
    wts = worktrees()
    main_wt = wts[0]['path']
    app_dir = os.path.join(main_wt, '.claude', 'worktrees')
    problems = 0

    if any(w['prunable'] for w in wts):
        print(('prune' if args.apply else 'would prune') + ' worktrees whose folder is gone:',
              ', '.join(w['path'] for w in wts if w['prunable']))
        if args.apply:
            git('worktree', 'prune')
    for w in wts:
        path = w['path']
        if w['prunable'] or inside(path, app_dir) or inside(here, path) or inside(ROOT, path):
            continue
        idle = (now - last_active(path)) / DAY
        merged = subprocess.run(['git', '-c', 'safe.directory=*', 'merge-base', '--is-ancestor', w['head'], 'origin/main'],
                                cwd=path, capture_output=True).returncode == 0
        clean = not git('status', '--porcelain', '--untracked-files=normal', cwd=path).strip()
        name = f'{path} [{w["branch"] or "detached " + w["head"][:8]}] idle {idle:.1f} d'
        if path != main_wt and not args.no_worktrees and merged and clean and idle >= args.worktree_days:
            print(f'{verb} worktree {name}: in origin/main, nothing uncommitted', flush=True)
            if args.apply:
                build = os.path.join(path, 'build')
                why = remove(build) if os.path.isdir(build) else None
                r = subprocess.run(['git', '-c', 'safe.directory=*', 'worktree', 'remove', '--force', path], cwd=ROOT,
                                   capture_output=True, text=True)
                why = why or (r.stderr.strip() if r.returncode else None)
                if why:
                    problems += 1
                    print(f'  not removed: {why}', flush=True)
                elif w['branch']:
                    git('branch', '-d', w['branch'], check=False)
            continue
        build = os.path.join(path, 'build')
        if os.path.isdir(build) and idle >= args.build_days:
            print(f'{verb} {build} ({name})', flush=True)
            if args.apply and (why := remove(build)):
                problems += 1
                print(f'  not removed: {why}', flush=True)

    # Not touched, only reported: a worktree folder git no longer knows, and full copies of the game.
    known = {os.path.normcase(w['path']) for w in wts}
    common = git('rev-parse', '--path-format=absolute', '--git-common-dir', cwd=main_wt).strip()
    origin = git('remote', 'get-url', 'origin', cwd=main_wt).strip()
    import gamedir
    real = gamedir.find()
    for p in neighbours(wts, main_wt, app_dir):
        if os.path.isfile(os.path.join(p, '.git')) and os.path.normcase(p) not in known and lost_worktree(p, common):
            print(f'worktree folder git no longer knows (look, then delete by hand): {p}')
        if os.path.isdir(os.path.join(p, '.git')) and os.path.normcase(p) != os.path.normcase(main_wt) \
                and same_repo(git('remote', 'get-url', 'origin', cwd=p, check=False).strip(), origin, main_wt):
            print(f'second clone of this repository (work in worktrees of {main_wt}; look, then delete by hand): {p}')
        for copy in game_copies(p, 5, real):
            print(f'full game copy (delete it once its test is done): {copy}')
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
