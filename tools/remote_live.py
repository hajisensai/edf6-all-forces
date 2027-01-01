"""Real-game tests on other people's laptops, so this machine stays free (2026-12-31: 「直接丢笔记本上测试就行，主要是
我这台电脑平时要用」).

  python tools/remote_live.py kit                 the zip its owner unpacks and double-clicks once (build/remote-live/)
  python tools/remote_live.py connect NAME USER@NUMBER [D:/EDF6RemoteTest]   remember a laptop, put the portable Python there
                                                      (everything in that folder when given), check it
  python tools/remote_live.py open NAME [off]     its owner does not use it: tests never wait for it to be idle, run at
                                                  normal priority, and the game window is on screen, in front, for
                                                  the owner to watch
  python tools/remote_live.py check               what is missing on each (game, plugin, Steam, power)
  python tools/remote_live.py run [--on NAME] [--anyway] SCRIPT ARGS...    one test there, e.g.
      python tools/remote_live.py run tests/autopilot/drive.py run range 1 60 run.log --shots shots
      python tools/remote_live.py run tools/perfrun.py bench:2000 --flip "ObjectUpdateMT=0" --normal-priority
  python tools/remote_live.py fetch JOB           join a job again after a dropped connection, and get its results

The owner's own Windows account, Steam and EDF6 are used. Their part is the kit alone: it installs OpenSSH (listening
on the laptop's 127.0.0.1 only), adds this machine's test key, and a startup task that dials our public SSH entry and
holds a reverse tunnel there (2026-12-31: 「你直接让他连我公网啊」). The window then shows the user name and a NUMBER
(the tunnel's port at the entry) for `connect`; from here the laptop is reached through the entry (ProxyJump).

The entry scripts themselves (drive.py run, perfrun.py, the *_run.py ...) come here on their own while a laptop is
connected (pylib/live_place.py), so `run` is rarely typed.

run: on the first laptop, in the order they were connected (--on: that one alone), that no test runs on; while tests
run on all of them it waits, up to 6 h. Exit code 76: none could take it, the test did not run. This worktree's
Python folders and built DLLs (build them first) go into a new folder there, and the script runs in the logged-in
desktop through tools/remote_live_agent.py. A local file or folder named in ARGS goes along; an output path outside the
worktree becomes out/<name> in the results. For
`drive.py run` this build's plugins are placed for the run. A --place override selects its plugin separately.
Use --installed to test both installed plugins instead. Whatever the
run wrote comes back into build/remote-live/<job>/. It refuses while the owner uses the laptop, plays, or is on battery
(--anyway: ask them first). The full mod must be installed there once with the normal installer.
Performance: compare only runs of the same laptop (--flip in one launch), never with this machine's numbers.

The laptops are kept in %APPDATA%/EDF6AllForces/remote-live.json, the key in ~/.ssh/edf6_remote_live. The entry
is machine-specific too: remote-live-tunnel.json beside it,
  {"host": "<public name>", "port": 22, "user": "<tunnel account>", "ports": [...], "jump": "root@<entry from here>",
   "host_key": "ssh-ed25519 AAAA..."}
with the tunnel key in ~/.ssh/edf6_remote_tunnel. That key goes to the owners, so its account at the entry must be able
to do nothing but listen on 127.0.0.1:<ports> (sshd_config: Match User, AllowTcpForwarding remote, PermitListen,
ForceCommand nologin, PermitTTY no).
"""
from __future__ import annotations

import base64
import hashlib
import json
import os
import re
import secrets
import shutil
import subprocess
import sys
import tarfile
import time
import urllib.request
import zipfile

import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import live_place  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CONFIG = live_place.CONFIG
KEY = os.path.join(os.path.expanduser('~'), '.ssh', 'edf6_remote_live')
TUNNEL = os.path.join(os.path.dirname(CONFIG), 'remote-live-tunnel.json')
TUNNEL_KEY = os.path.join(os.path.dirname(KEY), 'edf6_remote_tunnel')
OUT = os.path.join(ROOT, 'build', 'remote-live')
LAPTOP = '127.0.0.1'         # at the entry
REFUSED = live_place.NOT_RUN    # remote_live_agent.py's too: the laptop is in use
BUSY = 77                       # its too: another test took it first
WAIT_MAX_S = 6 * 3600
WAIT_STEP_S = 20
INPUT_LIMIT = 300e6         # more than this named in ARGS is not a test's input
BASE = 'EDF6RemoteTest'     # the folder in the owner's profile everything of ours is in
OPENSSH = ('https://github.com/PowerShell/Win32-OpenSSH/releases/download/10.0.0.0p2-Preview/OpenSSH-Win64-v10.0.0.0.msi',
           'ddec9c53864280759cf9f74791cefd387100e3946aa849a1c138a4ed1b96b7d9')
PYTHON = 'https://www.python.org/ftp/python/3.12.7/python-3.12.7-embed-amd64.zip'
PACKAGES = ('pillow==11.0.0', 'numpy==2.4.4', 'pefile==2024.8.26')
SOURCES = ('pylib', 'tools', 'testrange', 'tests', 'autoturret/tools', 'data', 'i18n', 'edf5campaign', 'CMakeLists.txt',
           'EDF6VehicleCrew.ini', 'edf5port/*.py', 'edf5port/*.json', 'edf41port/*.py', 'edf41port/*.json')
CREW = 'build/Mods/Plugins/EDF6VehicleCrew.dll'
TURRET = 'build/Mods/Plugins/EDF6AutoTurret.dll'
AUTOPILOT = 'build/tools/EDF6Autopilot.dll'
BUILT = (CREW, TURRET, AUTOPILOT)
PERF_BUILT = ('build/rip_sampler.exe', 'build/perf_ruler.exe', 'build/Mods/Plugins/EDF6VehicleCrew.pdb')
MAP = 'build/EDF6VehicleCrew.map'
NATIVE = 'build/pylib/edf6cmpl.dll'     # pylib/edf6native.py: textures, compression
BUILD_PARTS = (CREW, TURRET, *PERF_BUILT, MAP)    # what of another build's folder (--build DIR) a script reads
BESIDE = ('EDF6AutoTurret.dll', 'EDF6VehicleCrew.pdb')    # what a script looks for next to a VehicleCrew it is given
# These need the plugins alone; every other script gets the symbols and the measuring tools too, when they are built.
FIELD_CHECK = 'tests/autopilot/battle_feedback_run.py'
PLAIN = ('tests/autopilot/drive.py', 'tests/autopilot/live.py', 'tests/autopilot/smokecap_run.py')
# ASCII only: cmd.exe reads it in the machine's own code page.
STARTER = r'''@echo off
cd /d "%~dp0"
if not exist "%~dp0%%" goto unpack
set "KIT=%~dp0%%"
powershell -NoProfile -EncodedCommand @@
exit /b
:unpack
powershell -NoProfile -EncodedCommand ##
'''


def encoded(script: str) -> str:
    return base64.b64encode(script.encode('utf-16-le')).decode()


def starter(script: str) -> str:
    # The account is taken before the elevation: the administrator who says yes may be another one.
    elevate = ('$i = [Security.Principal.WindowsIdentity]::GetCurrent(); '
               '$a = \'-NoProfile -ExecutionPolicy Bypass -File "{0}" -User "{1}" -Sid {2}\' '
               '-f $env:KIT, $env:USERNAME, $i.User.Value; '
               'if ((& "$env:SystemRoot\\System32\\whoami.exe" /groups) -match "S-1-5-32-544") { $a += " -Admin" }; '
               'Start-Process powershell -Verb RunAs -ArgumentList $a')
    unpack = "Read-Host '请先把压缩包解压出来（右键 → 全部解压缩），再双击解压出来的这个文件。按回车关闭'"
    return STARTER.replace('%%', script).replace('@@', encoded(elevate)).replace('##', encoded(unpack)).replace('\n', '\r\n')


def download(url: str, sha256: str | None = None) -> str:
    path = os.path.join(OUT, 'cache', url.rsplit('/', 1)[1])
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not os.path.exists(path):
        print('downloading', url, flush=True)
        with urllib.request.urlopen(url, timeout=60) as r, open(path + '.tmp', 'wb') as f:
            shutil.copyfileobj(r, f)
        os.replace(path + '.tmp', path)
    if sha256 and digest(path) != sha256:
        os.remove(path)
        raise SystemExit(f'remote_live: {url} is not the file expected (sha256)')
    return path


def digest(path: str) -> str:
    with open(path, 'rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def tunnel() -> dict:
    try:
        with open(TUNNEL, encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        raise SystemExit(f'remote_live: no {TUNNEL} (see this script\'s docstring)') from None


def kit() -> int:
    entry = tunnel()
    for key, comment in ((KEY, 'edf6-remote-test'), (TUNNEL_KEY, 'edf6-remote-tunnel')):
        if not os.path.exists(key):
            os.makedirs(os.path.dirname(key), exist_ok=True)
            subprocess.run(['ssh-keygen', '-q', '-t', 'ed25519', '-N', '', '-C', comment, '-f', key], check=True)
    out = os.path.join(OUT, 'EDF6远程测试准备.zip')
    openssh = download(*OPENSSH)
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('双击我.cmd', starter('setup.ps1'))
        z.writestr('撤销.cmd', starter('undo.ps1'))
        for name, script in (('setup.ps1', 'remote_live_setup.ps1'), ('undo.ps1', 'remote_live_undo.ps1'),
                             ('tunnel.ps1', 'remote_live_tunnel.ps1')):
            with open(os.path.join(ROOT, 'tools', script), encoding='utf-8-sig') as f:
                z.writestr(name, f.read().encode('utf-8-sig'))    # Windows PowerShell reads UTF-8 only with a BOM
        z.write(KEY + '.pub', 'key.pub')
        z.write(TUNNEL_KEY, 'tunnel.key')
        z.writestr('tunnel.json', json.dumps({k: entry[k] for k in ('host', 'port', 'user', 'ports')}))
        z.writestr('known_hosts', f'[{entry["host"]}]:{entry["port"]} {entry["host_key"]}\n')
        z.write(openssh, 'openssh.msi')
    print(out)
    return 0


def options(cfg: dict) -> list[str]:
    """The laptop is its tunnel's port on the entry's loopback; known by its number, not by that address."""
    return ['-i', KEY, '-J', tunnel()['jump'], '-o', f'Port={cfg["number"]}', '-o', f'HostKeyAlias=edf6-laptop-{cfg["number"]}',
            '-o', 'IdentitiesOnly=yes', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=15',
            '-o', 'ServerAliveInterval=30', '-o', 'StrictHostKeyChecking=accept-new', '-o', 'User=' + cfg['user'].replace(' ', '\\ ')]


def config() -> dict:
    """Every laptop by name, in the order connected."""
    try:
        with open(CONFIG, encoding='utf-8') as f:
            return json.load(f)
    except FileNotFoundError:
        return {}


def laptop(name: str) -> dict:
    known = config()
    if name not in known:
        raise SystemExit(f'remote_live: no laptop {name!r} (known: {", ".join(known) or "none: `kit`, then `connect`"})')
    return known[name]


def ssh(cfg: dict, command: str) -> int:
    return subprocess.run(['ssh', *options(cfg), LAPTOP, command]).returncode


def put(cfg: dict, path: str, dest: str) -> None:
    subprocess.run(['scp', '-q', *options(cfg), path, f'{LAPTOP}:{dest}'], check=True)


def unpack(cfg: dict, archive: str, folder: str) -> None:
    """The local `archive` unpacked into the new remote `folder` (under BASE): a zip by .NET (the Python itself), a tar.gz
    by that Python. Windows' own tar.exe does not start on every laptop."""
    win = folder.replace('/', '\\')
    if ssh(cfg, f'cmd /c "mkdir {win}"'):
        raise ConnectionError(f'cannot make {folder} there')
    if archive.endswith('.zip'):
        sent = f'{folder}/upload.zip'
        how = ('powershell -NoProfile -Command "$ErrorActionPreference=\'Stop\'; Add-Type -A System.IO.Compression.FileSystem; '
               f"$d=(Resolve-Path '{win}').Path; [IO.Compression.ZipFile]::ExtractToDirectory($d+'\\upload.zip',$d)\"")
    else:
        sent = f'{folder}/upload.tar.gz'
        how = f'.\\{BASE}\\{cfg["python"]}\\python.exe -m tarfile -e {sent} {folder}'
    put(cfg, archive, sent)
    if ssh(cfg, how) or ssh(cfg, 'cmd /c "del ' + sent.replace('/', '\\') + '"'):
        raise ConnectionError(f'cannot unpack into {folder} there')


def portable_python() -> tuple[str, str]:
    """(zip, name) of a Python with the tests' packages that needs no installing there."""
    name = 'python-' + hashlib.sha256(' '.join((PYTHON, *PACKAGES)).encode()).hexdigest()[:8]
    out = os.path.join(OUT, 'cache', name + '.zip')
    if not os.path.exists(out):
        tree = os.path.join(OUT, 'cache', name)
        shutil.rmtree(tree, ignore_errors=True)
        with zipfile.ZipFile(download(PYTHON)) as z:
            z.extractall(tree)
        os.remove(os.path.join(tree, 'python312._pth'))    # with it, a script's own folder is not on sys.path
        subprocess.run([sys.executable, '-m', 'pip', 'install', '-q', '--only-binary', ':all:', '--python-version', '3.12',
                        '--platform', 'win_amd64', '--target', os.path.join(tree, 'Lib', 'site-packages'), *PACKAGES],
                       check=True)
        with zipfile.ZipFile(out + '.tmp', 'w', zipfile.ZIP_DEFLATED) as z:
            for at, _, names in os.walk(tree):
                for f in names:
                    z.write(os.path.join(at, f), os.path.relpath(os.path.join(at, f), tree))
        os.replace(out + '.tmp', out)
    return out, name


def ensure_python(cfg: dict) -> None:
    """This checkout's portable Python there, `cfg` naming it."""
    archive, name = portable_python()
    if cfg.get('python') == name:
        return
    if ssh(cfg, f'cmd /c "if not exist {BASE}\\{name}\\python.exe exit 1"'):
        ssh(cfg, f'cmd /c "if exist {BASE}\\{name} rmdir /s /q {BASE}\\{name}"')    # an upload cut short
        half = f'{name}-{secrets.token_hex(2)}'
        unpack(cfg, archive, f'{BASE}/{half}')
        if ssh(cfg, f'cmd /c "ren {BASE}\\{half} {name}"'):    # only a whole one has the name
            raise ConnectionError(f'cannot name {BASE}/{name} there')
    cfg['python'] = name
    for known, its in config().items():
        if its['number'] == cfg['number']:
            remember(known, its | {'python': name})


def probe(cfg: dict) -> int:
    """0: no test runs there, 1: one does, anything else: it cannot be reached."""
    script = (f"import msvcrt, os, sys\np = os.path.join({BASE!r}, 'jobs', 'running')\n"
              "if os.path.exists(p):\n    f = open(p, 'a+b'); f.seek(0)\n    try: msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)\n"
              "    except OSError: sys.exit(1)\n")
    return subprocess.run(['ssh', *options(cfg), LAPTOP, f'.\\{BASE}\\{cfg["python"]}\\python.exe -'],
                          input=script.encode()).returncode


def under(path: str, folder: str) -> str | None:
    """`path` relative to `folder` with forward slashes, None outside it."""
    try:
        rel = os.path.relpath(path, folder)
    except ValueError:    # another drive
        return None
    return None if rel == '.' or rel.split(os.sep)[0] == '..' else rel.replace(os.sep, '/')


def localize(args: list[str]) -> tuple[list[str], dict[str, str]]:
    """The script's arguments as they are there, and the local files they name: {path in the job: local path}. What is in
    the worktree keeps its place, an input from outside goes to inputs/<n>/, an output outside to out/. PATH=REST and
    PATH,PATH are looked into as well."""
    files: dict[str, str] = {}

    def there(word: str, build: bool = False) -> str:
        path = os.path.abspath(word)
        rel = under(path, ROOT)
        folder = os.path.isdir(path) and bool(re.search(r'[\\/]', word))
        if os.path.isfile(path) or folder:
            rel = rel or f'inputs/{len(files)}/{os.path.basename(path)}'
            found = [path]
            if folder:
                found = [os.path.join(base, n) for base, _, names in os.walk(path) for n in names] if not build else \
                    [p for p in (os.path.join(path, *f.split('/')[1:]) for f in BUILD_PARTS) if os.path.isfile(p)]
            elif os.path.basename(path) == 'EDF6VehicleCrew.dll':
                found += [p for p in (os.path.join(os.path.dirname(path), n) for n in BESIDE) if os.path.isfile(p)]
            top = path if folder else os.path.dirname(path)
            for f in found:
                at = f'{rel}/{under(f, top)}' if folder else f'{rel.rpartition("/")[0]}/{os.path.basename(f)}'.lstrip('/')
                files[at] = f
            if sum(map(os.path.getsize, files.values())) > INPUT_LIMIT:
                raise SystemExit(f'remote_live: {word} is too large to send to a laptop')
            return rel
        if os.path.isabs(word):
            return rel or f'out/{os.path.basename(path)}'
        return word

    def each(arg: str) -> str:
        head, eq, tail = arg.partition('=')
        if eq and not head.startswith('-') and (os.path.isfile(head) or os.path.isabs(head)):
            return there(head) + eq + tail
        if eq and head.startswith('--'):
            return head + eq + there(tail)
        parts = arg.split(',')
        if len(parts) > 1 and all(os.path.isfile(p) for p in parts):
            return ','.join(map(there, parts))
        return there(arg)

    return [args[0], *(there(a, True) if before == '--build' else each(a) for before, a in zip(args, args[1:]))], files


def canonical_script(script: str) -> str:
    # A .-relative, absolute or case-varied spelling must take the same
    # dispatch and packaging path as the entry script itself.
    path = os.path.normcase(os.path.realpath(os.path.join(ROOT, script)))
    for name in (FIELD_CHECK, *PLAIN, 'tools/perfrun.py'):
        if os.path.normcase(os.path.realpath(os.path.join(ROOT, name))) == path:
            return name
    return script.replace(chr(92), '/')


def job_files(script: str, *, installed: bool = False) -> list[str]:
    listed = subprocess.run(['git', '-C', ROOT, 'ls-files', '-z', '-co', '--exclude-standard', '--', *SOURCES],
                            check=True, capture_output=True).stdout.decode('utf-8').split('\0')
    built = (AUTOPILOT,) if installed else BUILT + (PERF_BUILT if script == 'tools/perfrun.py' else ())
    if script == FIELD_CHECK:
        built = BUILT + ('build/tools/EDF6LandBattleship.dll', NATIVE)
    else:
        # A drive job may also prepare/verify the map archive locally.
        # Include the optional CMPL accelerator without placing it in Mods.
        optional = (NATIVE,) if script in PLAIN else (*PERF_BUILT, MAP, NATIVE)
        built += tuple(f for f in optional if f not in built and os.path.isfile(os.path.join(ROOT, f)))
    missing = [f for f in built if not os.path.isfile(os.path.join(ROOT, f))]
    if missing:
        raise SystemExit(f'remote_live: build first, missing: {missing}')
    return [f for f in listed if f and os.path.isfile(os.path.join(ROOT, f))] + list(built)


def drive_run(args: list[str]) -> tuple[bool, tuple[str, ...]] | None:
    """Read only drive.py's DLL selection. Consume even option values that look like flags."""
    if args[0].replace('\\', '/') != 'tests/autopilot/drive.py' or args[1:2] != ['run']:
        return None
    values = iter(args[2:])
    installed = False
    place = []
    for option in values:
        if option == '--installed':
            installed = True
        elif option in live_place.DRIVE_VALUE_OPTIONS:
            value = next(values, None)
            if value is None:
                raise SystemExit(option + ' needs a value')
            if option == '--place':
                if '=' not in value:
                    raise SystemExit('--place needs SOURCE=DEST')
                place.append(value)
    return installed, tuple(place)


def with_plugins(args: list[str]) -> list[str]:
    """Keep a laptop's explicit selection. Place each other plugin from this worktree, wherever the caller stood."""
    selection = drive_run(args)
    if selection is None:
        return args
    installed, place = selection
    missing = live_place.unplaced_plugins(place, installed)
    if installed:
        return args
    result = args.copy()
    for name in missing:
        path = os.path.join(ROOT, 'build/Mods/Plugins/' + name)
        result.extend(('--place', f'{path}=Plugins/{name}'))
    return result


def upload(cfg: dict, args: list[str], anyway: bool, built: bool = True) -> str:
    job = time.strftime('%Y%m%d-%H%M%S-') + secrets.token_hex(2)
    os.makedirs(OUT, exist_ok=True)
    archive, spec = (os.path.join(OUT, job + ext) for ext in ('.tar.gz', '.json'))
    files = {'tools/remote_live_agent.py': '', 'pylib/gamedir.py': ''}
    if built:
        args = [canonical_script(args[0]), *args[1:]]
        selection = drive_run(args)
        required = job_files(args[0], installed=bool(selection and selection[0]))
        if selection:
            for pair in selection[1]:
                source = pair.partition('=')[0]
                if not os.path.isfile(source):
                    raise SystemExit(f'remote_live: missing --place source {source}')
        if args[0] == FIELD_CHECK:
            if len(args) != 2:
                raise SystemExit('battle_feedback_run takes only a new output folder on the laptop')
            live_place.check_field_output(args[1])
            named = {}
        else:
            args, named = localize(args)
        files = dict.fromkeys(required, '') | named
        case = os.path.join(ROOT, 'tmp', 'live.json')
        if args[0] == 'tests/autopilot/live.py' and os.path.isfile(case):    # its default, not named
            files['tmp/live.json'] = case
    files = {f: at or os.path.join(ROOT, f) for f, at in files.items()}
    try:
        with open(spec, 'w', encoding='utf-8') as f:
            json.dump({'args': args, 'anyway': anyway or cfg.get('open', False), 'visible': cfg.get('open', False),
                       'keep': cfg.get('keep', []),
                       'sha256': {f: digest(at) for f, at in files.items() if f.startswith(('build/', 'inputs/'))}}, f)
        with tarfile.open(archive, 'w:gz', compresslevel=6) as tar:
            for f, at in files.items():
                tar.add(at, f)
            tar.add(spec, 'job.json')
        ensure_python(cfg)
        print(f'remote_live: job {job}, {os.path.getsize(archive) / 1e6:.0f} MB', flush=True)
        unpack(cfg, archive, f'{BASE}/jobs/{job}')
    finally:
        for f in (archive, spec):
            if os.path.exists(f):
                os.remove(f)
    return job


def agent(cfg: dict, job: str, *args: str) -> int:
    folder = f'.\\{BASE}\\jobs\\{job}'
    return ssh(cfg, ' '.join([f'.\\{BASE}\\{cfg["python"]}\\python.exe', f'{folder}\\tools\\remote_live_agent.py', *args]))


def fetch(cfg: dict, job: str) -> int:
    rc = agent(cfg, job, 'start', f'.\\{BASE}\\jobs\\{job}')
    if rc == 255:
        print(f'remote_live: connection lost, the test goes on there: python tools/remote_live.py fetch {job}')
        return rc
    local = os.path.join(OUT, job)
    os.makedirs(local, exist_ok=True)
    archive = os.path.join(local, 'results.tar.gz')
    got = subprocess.run(['scp', '-q', *options(cfg), f'{LAPTOP}:{BASE}/jobs/{job}/results.tar.gz', archive])
    if got.returncode:
        print('remote_live: no results came back')
        return rc or 1
    with tarfile.open(archive) as tar:
        tar.extractall(local, filter='data')
    os.remove(archive)
    print(f'remote_live: exited {rc}; results in {local}')
    return rc


def run(names: list[str], args: list[str], anyway: bool) -> int:
    if not names:
        raise SystemExit('remote_live: no laptop yet: `kit`, then `connect NAME USER@NUMBER`')
    # Waiting is done here, not there: whichever is free first takes it, and nothing starts there once this command is gone.
    left, until, said = list(names), time.time() + WAIT_MAX_S, False
    while left and time.time() < until:
        for name in list(left):
            cfg = laptop(name)
            state = probe(cfg)
            if state == 1:
                continue
            if state:
                print(f'remote_live: {name} cannot be reached', flush=True)
                left.remove(name)
                continue
            print(f'remote_live: on {name}', flush=True)
            try:
                job = upload(cfg, args, anyway)
            except (ConnectionError, subprocess.CalledProcessError) as e:
                print(f'remote_live: could not send the test to {name}: {e}', flush=True)
                left.remove(name)
                continue
            os.makedirs(os.path.join(OUT, job))
            with open(os.path.join(OUT, job, 'laptop.txt'), 'w', encoding='utf-8') as f:
                f.write(name)
            rc = fetch(cfg, job)
            if rc not in (REFUSED, BUSY):
                return rc
            if rc == REFUSED:
                left.remove(name)
        if left:
            if not said:
                print(f'remote_live: waiting: another test runs on {", ".join(left)}', flush=True)
                said = True
            time.sleep(WAIT_STEP_S)
    print('remote_live: NOT RUN: no laptop could take the test. Leave it for later; it does not run on this machine instead',
          flush=True)
    return REFUSED


def rejoin(job: str) -> int:
    if not re.fullmatch(r'\d{8}-\d{6}-[0-9a-f]{4}', job) or not os.path.isdir(os.path.join(OUT, job)):
        raise SystemExit(f'remote_live: {job!r} is not a job of this worktree')
    with open(os.path.join(OUT, job, 'laptop.txt'), encoding='utf-8') as f:
        return fetch(laptop(f.read()), job)


def connect(name: str, target: str, folder: str = '') -> int:
    """`folder`: where everything of ours goes there, on another drive than the profile's (D:/EDF6RemoteTest)."""
    user, _, number = target.rpartition('@')
    if not user or not number.isdigit() or int(number) not in tunnel()['ports']:
        raise SystemExit('remote_live: connect NAME USER@NUMBER')
    cfg = {'user': user, 'number': int(number)}
    if ssh(cfg, 'cmd /c "ver"'):
        raise SystemExit(f'remote_live: cannot log in to laptop {number}')
    if folder:
        if not re.fullmatch(r'[A-Za-z]:[\\/][\w\\/-]+', folder):
            raise SystemExit(f'remote_live: {folder!r}: a plain full path, like D:/EDF6RemoteTest')
        win = folder.replace('/', '\\')
        if not ssh(cfg, f'cmd /c "if not exist {BASE} exit 1"') and ssh(cfg, f'cmd /c "dir /al /b | findstr /x {BASE} >nul"'):
            raise SystemExit(f'remote_live: {BASE} is already a folder in the profile there: move it to {folder} first')
        if ssh(cfg, f'cmd /c "if not exist {BASE} (if not exist {win} mkdir {win}) & (if not exist {BASE} mklink /J {BASE} {win})"'):
            raise SystemExit(f'remote_live: cannot put {BASE} at {folder} there')
    ensure_python(cfg)
    remember(name, config().get(name, {}) | cfg)
    return check(cfg)


def remember(name: str, cfg: dict) -> None:
    known = config() | {name: cfg}
    os.makedirs(os.path.dirname(CONFIG), exist_ok=True)
    with open(CONFIG, 'w', encoding='utf-8') as f:
        json.dump(known, f, ensure_ascii=False, indent=1)


def check(cfg: dict) -> int:
    return agent(cfg, upload(cfg, ['check'], False, built=False), 'check')


def main(argv: list[str]) -> int:
    cmd, rest = (argv[0], argv[1:]) if argv else ('', [])
    if cmd == 'kit' and not rest:
        return kit()
    if cmd == 'connect' and len(rest) in (2, 3):
        return connect(*rest)
    if cmd == 'open' and len(rest) in (1, 2) and rest[1:] in ([], ['off']):
        remember(rest[0], laptop(rest[0]) | {'open': rest[1:] != ['off']})
        return 0
    if cmd == 'check' and not rest:
        worst = 0
        for name, cfg in config().items():
            print(f'== {name}', flush=True)
            worst = check(cfg) or worst
        return worst
    if cmd == 'fetch' and len(rest) == 1:
        return rejoin(rest[0])
    if cmd == 'run':
        names, anyway = list(config()), False
        while rest[:1] == ['--anyway'] or (rest[:1] == ['--on'] and len(rest) > 1):
            if rest[0] == '--on':
                names, rest = [rest[1]], rest[2:]
            else:
                anyway, rest = True, rest[1:]
        if rest and os.path.isfile(os.path.join(ROOT, rest[0])):
            rest[0] = canonical_script(rest[0])
            return run(names, with_plugins(rest), anyway)
    print(__doc__)
    return 0 if cmd in ('-h', '--help') else 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
