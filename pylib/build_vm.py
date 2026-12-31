"""Shared host lease, snapshot transfer and checkout for the Windows build VM."""
from __future__ import annotations

from contextlib import contextmanager
import os
import posixpath
import re
import shlex
import subprocess
import sys
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-check.json')
RENEW_S = 240
SSH_OPTS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=30']
BUSY = 3


def _git(*args: str, env: dict | None = None) -> str:
    return subprocess.run(['git', '-C', ROOT, *args], check=True, capture_output=True, text=True,
                          env=env).stdout.strip()


def ssh(target: str, command: str, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(['ssh', *SSH_OPTS, target, command], **kw)


def other_leases(status, own):
    """The tail of status is ls -l. Our own entry must be present to trust an empty list of peers."""
    leases = []
    valid = status.returncode == 0
    listing = False
    for line in status.stdout.splitlines():
        if not line.strip():
            continue
        if not listing and re.fullmatch(r'total\s+\d+', line):
            listing = True
            continue
        if not listing and not line.startswith('-'):
            continue
        listing = True
        fields = line.split()
        if len(fields) == 9 and fields[0].startswith('-') and re.fullmatch(r'[\w.-]+-\d+', fields[-1]):
            leases.append(fields[-1])
        else:
            valid = False
    peers = [item for item in leases if item != own]
    if not valid or leases.count(own) != 1:
        print('Cannot verify host leases, skipping cleanup', file=sys.stderr)
        peers.append('?')
    return peers


@contextmanager
def leased(cfg, name):
    lease = f'{name}-{os.getpid()}'
    stop = threading.Event()

    def call(action, **kw):
        cmd = f'{cfg["lease_cmd"]} {action}'
        return ssh(cfg['host_ssh'], cmd if action == 'status' else f'{cmd} {shlex.quote(lease)}', **kw)

    def renew():
        while not stop.wait(RENEW_S):
            if call('renew', capture_output=True).returncode:
                print('PVE lease renewal failed', file=sys.stderr, flush=True)

    result = call('acquire').returncode
    if result == BUSY:
        yield None
        return
    try:
        if result:
            raise SystemExit('Cannot start PVE build VM')
        threading.Thread(target=renew, daemon=True).start()
        peers = other_leases(call('status', capture_output=True, encoding='utf-8', errors='replace'), lease)
        if any(item.rpartition('-')[0].casefold() == name.casefold() for item in peers):
            print(f'{name} 正在被另一次运行使用', file=sys.stderr)
            raise SystemExit(BUSY)
        yield [lease, *peers]
    finally:
        stop.set()
        call('release', check=True)


def prepare(cfg, name, snap, leases, *, include_main=False):
    vm, repo = cfg['ssh'], cfg['repo']
    q = shlex.quote(repo)
    ssh(vm, f'test -d {q} || git init -q --bare {q}', check=True)
    refs = [f'{snap}:refs/heads/rc/{name}/{snap}']
    if include_main:
        refs = [f'+{snap}:refs/heads/rc/{name}', '+refs/remotes/origin/main:refs/remotes/origin/main']
    _git('push', '-q', f'{vm}:{repo}', *refs)
    root = posixpath.join(posixpath.dirname(repo.rstrip('/')), 'auto')
    prepare_cmd = shlex.join(['python', '-X', 'utf8', '-', 'prepare', name, snap, repo, *leases])
    # Both callers must see the snapshot in the directory Git Bash will actually use.
    cmd = (f'set -e; tree=$({prepare_cmd}); '
           f'case "$tree" in {shlex.quote(name)}|{shlex.quote(name)}-[0-9]*) ;; *) exit 2 ;; esac; '
           f'test "$(git -C {shlex.quote(root)}/"$tree" rev-parse --verify HEAD)" = {shlex.quote(snap)}; '
           'printf "%s\\n" "$tree"')
    with open(os.path.join(ROOT, 'pylib', 'vm_trees.py'), 'rb') as f:
        done = ssh(vm, cmd, stdin=f, stdout=subprocess.PIPE, encoding='utf-8')
    if done.returncode:
        raise SystemExit(done.returncode)
    actual = done.stdout.strip()
    if not re.fullmatch(r'[\w.-]+(?<!\.)', actual):
        raise ValueError(f'invalid VM checkout name: {actual!r}')
    return posixpath.join(root, actual)
