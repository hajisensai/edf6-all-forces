"""Shared SSH and Git helpers for the leased Windows build VM."""
from __future__ import annotations

import os
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = os.path.join(os.environ.get('APPDATA') or os.path.expanduser('~'), 'EDF6AllForces', 'remote-check.json')
RENEW_S = 240
SSH_OPTS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15', '-o', 'ServerAliveInterval=30']
BUSY = 3   # the host's acquire: the build machine may not start now (it does not queue)


def _git(*args: str, env: dict | None = None) -> str:
    return subprocess.run(['git', '-C', ROOT, *args], check=True, capture_output=True, text=True,
                          env=env).stdout.strip()


def ssh(target: str, command: str, **kw) -> subprocess.CompletedProcess:
    return subprocess.run(['ssh', *SSH_OPTS, target, command], **kw)
