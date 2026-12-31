"""Shared SSH and Git helpers for the leased Windows build VM."""
from __future__ import annotations

import os
import shlex
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-check.json')
RENEW_S = 240
SSH_OPTS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=30']
BUSY = 3   # the host's acquire: the build machine may not start now (it does not queue)


def _git(*args: str, env: dict | None = None) -> str:
    return subprocess.run(['git', '-C', ROOT, *args], check=True, capture_output=True, text=True,
                          env=env).stdout.strip()


def prune(vm: str, worktrees: str, keep: str) -> None:
    """Free the VM's disk of the worktrees nobody uses (pylib/vm_prune.py) but `keep`. A failure is told, not fatal: the
    run itself fails on a full disk."""
    with open(os.path.join(ROOT, 'pylib', 'vm_prune.py'), 'rb') as f:
        rc = ssh(vm, f'python - {shlex.quote(keep)} {shlex.quote(worktrees)}', stdin=f).returncode
    if rc:
        print(f'build_vm: the worktrees\' cleaning exited {rc}', flush=True)


def ssh(target: str, command: str, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(['ssh', *SSH_OPTS, target, command], **kw)
