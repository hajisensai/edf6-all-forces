"""Build VM stdin entry point: python - prepare NAME SNAP REPO LEASE_ID [OTHER_LEASE ...].

Only our journal authorizes a checkout or removal. stdout is the selected basename.
"""
from __future__ import annotations

import errno
import itertools
import json
import math
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import time

README = '此处的工作树由脚本自动创建和删除，build/ 归脚本所有。不要在这里保存东西。\n'
ERRORS = (OSError, ValueError, OverflowError)
NAME = re.compile(r'[\w.-]+(?<!\.)')


def git(at, *args):
    result = subprocess.run(['git', '--no-optional-locks', '-C', at, *args], capture_output=True)
    # status can exit successfully after warning that it could not read a directory.
    if result.returncode or result.stderr:
        raise ValueError(f"git {args[0]}: {result.stderr.decode('utf-8', 'replace').strip() or result.returncode}")
    return result.stdout.decode('utf-8').rstrip('\n')


def lock(fd, timeout=600):
    """Closing the file releases the OS lock, including on process death."""
    end = time.monotonic() + timeout
    while True:
        try:
            if os.name == 'nt':
                import msvcrt
                msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
            else:
                import fcntl
                fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return
        except OSError as e:
            if e.errno not in (errno.EACCES, errno.EAGAIN, errno.EDEADLK):
                raise
            left = end - time.monotonic()
            if left <= 0:
                print('vm_trees: lock timeout', file=sys.stderr)
                raise SystemExit(3)
            time.sleep(min(left, 0.2))


def link(info):
    return stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT


def plain(path):
    if link(path.lstat()):
        raise ValueError(f'link or reparse point: {path}')


def present(path):
    try:
        path.lstat()
        return True
    except FileNotFoundError:
        return False


def delete(tree):
    def remove(path):
        info = path.lstat()
        if link(info):
            if getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_DIRECTORY:
                path.rmdir()
            else:
                path.unlink()
            return
        if not info.st_mode & stat.S_IWRITE:
            path.chmod(info.st_mode | stat.S_IWRITE)
        if stat.S_ISDIR(info.st_mode):
            for child in path.iterdir():
                remove(child)
            path.rmdir()
        else:
            path.unlink()

    path = str(tree.absolute())
    if os.name == 'nt' and not path.startswith('\\\\?\\'):
        path = '\\\\?\\UNC\\' + path[2:] if path.startswith('\\\\') else '\\\\?\\' + path
    remove(Path(path))


def save(file, record):
    with tempfile.NamedTemporaryFile('w', dir=file.parent, delete=False) as tmp:
        json.dump(record, tmp)
        tmp.flush()
        os.fsync(tmp.fileno())
    os.replace(tmp.name, file)


def read(file):
    plain(file)
    if not NAME.fullmatch(file.stem):
        raise ValueError('invalid record name')
    row = json.loads(file.read_text('utf-8'))
    if (not isinstance(row, dict) or row.get('state') not in ('ready', 'removing')
            or not all(isinstance(row.get(k), str) and row[k] for k in ('path', 'gitdir', 'snap'))
            or not isinstance(row.get('used'), (int, float)) or not math.isfinite(row['used'])):
        raise ValueError('invalid record')
    return row


def verify(tree, common, row=None):
    """A removing record survives loss of .git. Still check every remaining pointer."""
    removing = row and row['state'] == 'removing'
    if row and Path(row['path']) != tree.resolve():
        raise ValueError('registered path changed')
    admin = Path(row['gitdir']) if row else None
    checkout = present(tree)
    if checkout:
        plain(tree)
        dot = tree / '.git'
        if not removing or present(dot):
            plain(dot)
            shared, actual = git(tree, 'rev-parse', '--path-format=absolute', '--git-common-dir', '--git-dir').splitlines()
            if Path(shared).resolve() != common or (admin and Path(actual).resolve() != admin):
                raise ValueError('repository or gitdir changed')
            admin = Path(actual).resolve()
    elif not removing:
        raise ValueError('missing or redirected checkout')
    if admin.parent != common / 'worktrees' or admin != admin.resolve():
        raise ValueError('gitdir outside repository worktrees')
    if checkout or present(admin):
        plain(admin)
        for pointer, expected in [('gitdir', tree.resolve() / '.git'), ('commondir', common)]:
            path = admin / pointer
            if checkout or present(path):
                plain(path)
                if (admin / path.read_text('utf-8').rstrip('\n')).resolve() != expected:
                    raise ValueError(f'wrong {pointer} pointer')
    return admin


def clean(tree, common, row):
    admin = verify(tree, common, row)
    if row['state'] != 'ready' or git(tree, 'rev-parse', 'HEAD') != row['snap']:
        raise ValueError('unfinished removal or HEAD changed')
    for entry in git(tree, 'worktree', 'list', '--porcelain', '-z').split('\0\0'):
        path, *flags = entry.split('\0')
        if path.startswith('worktree ') and Path(path[9:]) == tree.resolve():
            if any(f.partition(' ')[0] == 'locked' for f in flags):
                raise ValueError('locked worktree')
            break
    else:
        raise ValueError('not in git worktree list')
    for entry in git(tree, 'ls-files', '-v', '-z').split('\0'):
        if entry and (entry[0].islower() or entry[0] == 'S'):
            raise ValueError(f'hidden index entry: {entry}')
    for entry in git(tree, 'status', '--porcelain', '-z', '--ignored', '--untracked-files=all').split('\0'):
        path = entry[3:]
        if entry.startswith('!! ') and (path.startswith('build/') or '__pycache__' in path.split('/')[:-1]):
            continue
        if entry:
            raise ValueError(f'local change: {entry}')
    return admin


def kept(name, error):
    print(f'vm_trees: kept {name}: {error}', file=sys.stderr)


def cleanup(root, registry, common, name):
    records = []
    for file in registry.glob('*.json'):
        try:
            row = read(file)
            records.append((file, row))
        except ERRORS as e:
            kept(file.stem, e)
    now = time.time()
    for file, row in sorted(records, key=lambda item: item[1]['used']):
        tree = root / file.stem
        try:
            if row['state'] == 'removing':
                admin = verify(tree, common, row)
            else:
                age = now - row['used']
                if tree == root / name or age <= 6 * 3600 or (age <= 3 * 86400 and shutil.disk_usage(root).free >= 40 * 2**30):
                    continue
                admin = clean(tree, common, row)
                save(file, dict(row, state='removing'))
            for path in (tree, admin):
                if present(path):
                    delete(path)
            file.unlink()
        except ERRORS as e:
            kept(file.stem, e)


def prepare(name, snap, repo, lease, *others):
    repo = Path(repo)
    if not repo.is_absolute() or repo == repo.parent or not NAME.fullmatch(name):
        raise ValueError('expected an absolute repository path and a worktree name')
    if not re.fullmatch(re.escape(name) + r'-\d+', lease) or not re.fullmatch('[a-f0-9]{40}|[a-f0-9]{64}', snap):
        raise ValueError('expected a matching lease and a commit id')
    root, registry = repo.parent / 'auto', repo / 'edf6-auto'
    registry.mkdir(exist_ok=True)
    plain(registry)
    with (registry / 'lock').open('a+b') as handle:
        lock(handle.fileno())
        common = Path(git(repo, 'rev-parse', '--path-format=absolute', '--git-common-dir')).resolve()
        if common not in (repo.resolve(), repo.resolve() / '.git'):
            raise ValueError('wrong repository')
        root.mkdir(exist_ok=True)
        plain(root)
        if not present(root / 'README.txt'):
            (root / 'README.txt').write_text(README, encoding='utf-8')
        if not others:
            cleanup(root, registry, common, name)
        peers = {item.rpartition('-')[0].casefold() for item in others}
        for i in itertools.count(1):
            actual = name if i == 1 else f'{name}-{i}'
            tree, file = root / actual, registry / (actual + '.json')
            # A job named x can itself be using x-2. An incomplete listing proves no checkout idle.
            if actual.casefold() in peers or (present(file) and
                    ('?' in others or re.sub(r'-\d+$', '', actual.casefold()) in peers)):
                kept(actual, 'possibly leased')
                continue
            if present(file):
                try:
                    clean(tree, common, read(file))
                except ERRORS as e:
                    kept(actual, e)
                    continue
                git(tree, 'checkout', '-q', '--detach', '--no-overwrite-ignore', snap)
            elif present(tree):
                kept(actual, 'not registered')
                continue
            else:
                git(repo, 'worktree', 'add', '-q', '--detach', tree, snap)
            admin = verify(tree, common)
            save(file, dict(path=str(tree.resolve()), gitdir=str(admin), snap=snap, used=time.time(), state='ready'))
            return actual


if __name__ == '__main__':
    if sys.argv[1:2] != ['prepare']:
        sys.exit('expected prepare NAME SNAP REPO LEASE_ID [OTHER_LEASE ...]')
    print(prepare(*sys.argv[2:]))
