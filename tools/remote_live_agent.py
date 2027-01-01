"""The laptop's side of tools/remote_live.py (standard library only; it runs there from the uploaded job folder).

  remote_live_agent.py check          what a test needs, one line each (over SSH)
  remote_live_agent.py start JOB      hand the job to the logged-in desktop, stream its log, exit with its code (over SSH)
  remote_live_agent.py exec JOB       run the job (the scheduled task start registers; never call it over SSH)

Why a task: a process started by sshd sits in session 0, without a desktop, and the game has no window there. A task
with an interactive logon runs in the session of the user who is logged in. The job outlives a dropped connection.
"""
from __future__ import annotations

import ctypes
import hashlib
import json
import msvcrt
import os
import re
import shutil
import subprocess
import sys
import tarfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EDF6_APP = 2291060
IDLE_MIN_S = 300        # the owner touched the mouse or keyboard less than this ago: the laptop is in use
START_WAIT_S = 60
STEAM_WAIT_S = 120
KEEP_JOBS = 5
BUSY = 77               # another test took the laptop first: remote_live.py waits
REFUSED = 76            # not one of ours elsewhere (gamelease's WAIT_EXPIRED is 75)
JOB_NAME = re.compile(r'\d{8}-\d{6}-[0-9a-f]{4}')


def read(path: str) -> str:
    with open(path, encoding='utf-8') as f:
        return f.read()


def write(path: str, text: str) -> None:
    with open(path + '.tmp', 'w', encoding='utf-8') as f:
        f.write(text)
    os.replace(path + '.tmp', path)


def lock(path: str):
    """`path` held by this process until it ends, however it ends; None while another one holds it."""
    f = open(path, 'a+b')
    f.seek(0)
    try:
        msvcrt.locking(f.fileno(), msvcrt.LK_NBLCK, 1)
    except OSError:
        f.close()
        return None
    return f


def steam_app() -> int:
    """The Steam app running now, 0 when none."""
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r'Software\Valve\Steam') as k:
            return int(winreg.QueryValueEx(k, 'RunningAppID')[0])
    except OSError:
        return 0


def idle_seconds() -> float:
    class LastInput(ctypes.Structure):
        _fields_ = [('size', ctypes.c_uint), ('tick', ctypes.c_uint)]

    info = LastInput(ctypes.sizeof(LastInput), 0)
    if not ctypes.windll.user32.GetLastInputInfo(ctypes.byref(info)):
        raise ctypes.WinError()
    return ((ctypes.windll.kernel32.GetTickCount() - info.tick) & 0xFFFFFFFF) / 1000


def on_battery() -> bool:
    status = (ctypes.c_ubyte * 12)()
    return bool(ctypes.windll.kernel32.GetSystemPowerStatus(status)) and status[0] == 0


def in_use() -> str | None:
    """Why the laptop is not ours to use right now, None when it is."""
    app = steam_app()
    if app not in (0, EDF6_APP):    # EDF6 itself: a test (below), or the owner's own game, which drive.py refuses
        return f'the owner is playing Steam app {app}'
    sys.path.insert(0, os.path.join(ROOT, 'pylib'))
    import gamedir
    import gamelease
    if gamelease.holder(gamedir.find_or_dev()):
        return 'another test runs there'
    idle = idle_seconds()
    if idle < IDLE_MIN_S:
        return f'the owner used the laptop {idle:.0f} s ago (wanted: {IDLE_MIN_S} s idle)'
    return 'the laptop runs on battery' if on_battery() else None


def pack_installed(game: str) -> bool:
    """The pack is in Mods-AllForces, in Mods only while it is mounted (allforces_launch.py)."""
    return any(os.path.isfile(os.path.join(game, mods, '.edf6vc_files.json')) for mods in ('Mods-AllForces', 'Mods'))


def wrong_mods(keep: list[str]) -> str | None:
    """Why the game folder is not as the tests need it. `keep`: folders the owner wants left alone; one that is gone may be his Mods of the moment."""
    sys.path.insert(0, os.path.join(ROOT, 'pylib'))
    import gamedir
    game = gamedir.find_or_dev()
    gone = [name for name in keep if not os.path.isdir(os.path.join(game, name))]
    if gone:
        return f'{", ".join(gone)} not in {game}: the owner plays with it now?'
    return None if pack_installed(game) else f'the pack is not installed in {game}'


def steam_up() -> str | None:
    """Steam running and signed in, started in the background when the owner does not have it start with Windows."""
    import winreg

    def value(key: str, name: str):
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, key) as k:
                return winreg.QueryValueEx(k, name)[0]
        except OSError:
            return None

    def running() -> bool:
        found = subprocess.run(['tasklist', '/fi', 'imagename eq steam.exe'], capture_output=True, text=True, errors='replace',
                               creationflags=subprocess.CREATE_NO_WINDOW).stdout
        return 'steam.exe' in found.lower()

    def signed_in() -> bool:
        return running() and bool(value(r'Software\Valve\Steam\ActiveProcess', 'ActiveUser'))

    if signed_in():
        return None
    exe = value(r'Software\Valve\Steam', 'SteamExe')
    if not exe or not os.path.isfile(exe):
        return 'Steam is not installed for this user'
    if not running():    # normal priority: this task is below it, and the owner's games would inherit that from this Steam
        subprocess.Popen([exe, '-silent'], cwd=os.path.dirname(exe), creationflags=subprocess.NORMAL_PRIORITY_CLASS)
    deadline = time.time() + STEAM_WAIT_S
    while time.time() < deadline:
        time.sleep(2)
        if signed_in():
            time.sleep(10)    # signed in; its own windows and updates settle
            return None
    return f'Steam is not signed in ({STEAM_WAIT_S} s waited)'


def make_folders(job: str, args: list[str]) -> None:
    """The folders of the outputs ARGS name: they exist where the command was typed."""
    for arg in args[1:]:
        word = arg.partition('=')[2] if arg.startswith('--') else arg
        rel = os.path.normpath(word)
        if re.fullmatch(r'[^=:*?"<>|]+', word) and os.path.dirname(rel) and not os.path.isabs(rel) and not rel.startswith('..'):
            os.makedirs(os.path.join(job, os.path.dirname(rel)), exist_ok=True)


def back_up_saves(job: str) -> None:
    saves = os.path.join(os.environ['LOCALAPPDATA'], 'EarthDefenceForce6', 'SAVE_DATA')
    if os.path.isdir(saves):
        shutil.copytree(saves, os.path.join(job, 'saves-before'))


def wrong_files(job: str, manifest: dict[str, str]) -> list[str]:
    bad = []
    for rel, sha in manifest.items():
        with open(os.path.join(job, rel), 'rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() != sha:
                bad.append(rel)
    return bad


def pack_results(job: str, since: float) -> None:
    """Every file the run wrote in its folder: logs, pictures, reports."""
    out = os.path.join(job, 'results.tar.gz')
    with tarfile.open(out + '.tmp', 'w:gz') as tar:
        for base, dirs, files in os.walk(job):
            dirs[:] = [d for d in dirs if d not in ('__pycache__', 'saves-before', 'symbols', '.temp')]
            for name in files:
                path = os.path.join(base, name)
                if not name.startswith('results.tar.gz') and os.path.getmtime(path) >= since:
                    tar.add(path, os.path.relpath(path, job))
    os.replace(out + '.tmp', out)


def exec_job(job: str) -> int:
    spec = json.loads(read(os.path.join(job, 'job.json')))
    since = time.time()
    alive = lock(os.path.join(job, 'alive'))    # before `started`: who sees that one may look whether we live (start)
    write(os.path.join(job, 'started'), str(os.getpid()))
    # Awake for the run only (system + display); the state ends with this process, no power setting is changed.
    ctypes.windll.kernel32.SetThreadExecutionState(0x80000003)
    rc, turn = 1, None
    with open(os.path.join(job, 'job.log'), 'w', encoding='utf-8', buffering=1) as log:
        try:
            # One at a time: a second one would wait for the game and start whenever that is free, the owner back or not.
            running = os.path.join(os.path.dirname(job), 'running')
            turn = lock(running)
            until = time.time() + 4    # remote_live.py's probe holds it for a moment
            while not turn and time.time() < until:
                time.sleep(1)
                turn = lock(running)
            why = None if not turn else (None if spec['anyway'] else in_use()) or wrong_mods(spec.get('keep', [])) or steam_up()
            bad = wrong_files(job, spec['sha256'])
            if not turn:
                rc = BUSY
            elif why:
                rc = REFUSED
                log.write(f'remote_live: not started: {why} (--anyway: although the owner uses it; ask them first)\n')
            elif bad:
                log.write(f'remote_live: not started: these arrived damaged: {bad}\n')
            else:
                back_up_saves(job)
                python = os.path.join(os.path.dirname(sys.executable), 'python.exe')
                env = dict(os.environ, PYTHONIOENCODING='utf-8', PYTHONUNBUFFERED='1',
                           EDF6_LIVE_HERE='1')    # pylib/live_place.py: this is where it runs
                os.makedirs(os.path.join(job, 'out'), exist_ok=True)
                make_folders(job, spec['args'])
                env['TEMP'] = env['TMP'] = os.path.join(job, '.temp')    # with everything else of ours, off the system drive
                os.makedirs(env['TEMP'], exist_ok=True)
                if spec.get('visible'):
                    env['EDF6_LIVE_VISIBLE'] = env['EDF6_NORMAL_PRIORITY'] = '1'
                    # A task starts below normal, and what it starts inherits that: nobody is there to make way for.
                    ctypes.windll.kernel32.SetPriorityClass(ctypes.c_void_p(-1), 0x20)
                rc = subprocess.run([python, *spec['args']], cwd=job, env=env, stdin=subprocess.DEVNULL, stdout=log,
                                    stderr=subprocess.STDOUT, creationflags=subprocess.CREATE_NO_WINDOW).returncode
        except Exception as e:  # noqa: BLE001  no console here: the log is where a failure can be seen
            log.write(f'remote_live: {type(e).__name__}: {e}\n')
    try:
        pack_results(job, since)
    finally:
        write(os.path.join(job, 'rc'), str(rc))
        for f in (alive, turn):
            if f:
                f.close()
    return rc


def clean_up_cut_off(job: str) -> bool:
    """The job's process is gone without a result (restart, sign-out, the task's time limit): what its test placed in
    the game goes back, and it ends as failed with what it wrote. False when the game could not be put back (it still
    runs, say): the job stays open, so the next fetch tries again."""
    back = True
    with open(os.path.join(job, 'job.log'), 'a', encoding='utf-8') as log:
        log.write('\nremote_live: the test was cut off there (restart, sign-out or the 12 h limit); putting the game back\n')
        log.flush()
        drive = os.path.join(job, 'tests', 'autopilot', 'drive.py')
        if os.path.isfile(drive):
            try:
                back = not subprocess.run([sys.executable, drive, 'restore'], cwd=job, env=dict(os.environ, PYTHONIOENCODING='utf-8'),
                               stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, timeout=300).returncode
            except subprocess.TimeoutExpired:
                back = False
        if not back:
            log.write('remote_live: the game is NOT put back; close it there and fetch this job again\n')
    try:
        pack_results(job, os.path.getmtime(os.path.join(job, 'started')))
    finally:
        if back:
            write(os.path.join(job, 'rc'), '1')
    return back


def prune(jobs: str) -> None:
    """Finished jobs past the newest KEEP_JOBS go, and checks and jobs that never started (only folders named as ours
    are); one cut off stays until it is fetched (clean_up_cut_off)."""
    ours = sorted(n for n in os.listdir(jobs) if JOB_NAME.fullmatch(n))
    done = [n for n in ours if os.path.isfile(os.path.join(jobs, n, 'rc'))]
    for name in ours:
        path = os.path.join(jobs, name)
        if not os.path.exists(os.path.join(path, 'started')) and time.time() - os.path.getmtime(path) > 86400:
            shutil.rmtree(path, ignore_errors=True)
    ran = []
    for name in done:
        with open(os.path.join(jobs, name, 'rc'), encoding='utf-8') as f:
            if f.read().strip() not in (str(BUSY), str(REFUSED)):    # those hold no results
                ran.append(name)
                continue
        if time.time() - os.path.getmtime(os.path.join(jobs, name, 'rc')) > 3600:
            shutil.rmtree(os.path.join(jobs, name), ignore_errors=True)
    for name in ran[:-KEEP_JOBS]:
        shutil.rmtree(os.path.join(jobs, name), ignore_errors=True)


def launch_task(job: str) -> None:
    def q(s: str) -> str:
        return "'" + s.replace("'", "''") + "'"

    pythonw = os.path.join(os.path.dirname(sys.executable), 'pythonw.exe')
    name = 'EDF6RemoteTest-' + os.path.basename(job)
    script = f'''$ErrorActionPreference = 'Stop'; $ProgressPreference = 'SilentlyContinue'
$a = New-ScheduledTaskAction -Execute {q(pythonw)} -Argument {q(f'"{os.path.abspath(__file__)}" exec "{job}"')}
$p = New-ScheduledTaskPrincipal -UserId ([Security.Principal.WindowsIdentity]::GetCurrent().Name) -LogonType Interactive -RunLevel Limited
$s = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -ExecutionTimeLimit (New-TimeSpan -Hours 12)
Register-ScheduledTask -TaskName {q(name)} -Action $a -Principal $p -Settings $s -Force | Out-Null
Start-ScheduledTask -TaskName {q(name)}'''
    subprocess.run(['powershell', '-NoProfile', '-Command', script], check=True)


def drop_task(job: str) -> None:
    name = 'EDF6RemoteTest-' + os.path.basename(job)
    subprocess.run(['schtasks', '/delete', '/f', '/tn', name], capture_output=True)


def start(job: str) -> int:
    """Also joins a job already started (after a dropped connection)."""
    started, rc, log = (os.path.join(job, n) for n in ('started', 'rc', 'job.log'))
    if not os.path.exists(started):
        prune(os.path.dirname(job))
        try:
            launch_task(job)
        except (OSError, subprocess.CalledProcessError) as e:
            print(f'remote_live: the task could not be made: {e}', flush=True)
            return REFUSED
        deadline = time.time() + START_WAIT_S
        while not os.path.exists(started):
            if time.time() > deadline:
                drop_task(job)
                print('remote_live: the task did not start: is the owner logged in to Windows?', flush=True)
                return REFUSED
            time.sleep(0.5)
    at = 0
    while True:
        over = os.path.exists(rc)    # looked at before the log, so its last lines are printed
        if os.path.exists(log):
            with open(log, 'rb') as f:
                f.seek(at)
                new = f.read()
            at += len(new)
            sys.stdout.buffer.write(new)
            sys.stdout.buffer.flush()
        if over:
            drop_task(job)
            return int(read(rc))
        gone = lock(os.path.join(job, 'alive'))
        if gone:
            back = os.path.exists(rc) or clean_up_cut_off(job)
            gone.close()
            if not back:
                print('remote_live: the game there is NOT put back; close it and fetch this job again', flush=True)
                return 1
            continue
        time.sleep(1)


def epic_services() -> bool:
    """Epic Online Services installed: Steam installs it (the game's installscript.vdf) at the first launch from Steam,
    which the tests skip; without it the game stops at "ErrorCode: 2_0" (2026-12-31, the first laptop)."""
    import winreg
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\Epic Games\EOS\UserHelper', 0,
                            winreg.KEY_READ | winreg.KEY_WOW64_32KEY) as key:
            return os.path.isfile(winreg.QueryValueEx(key, 'Path')[0])
    except OSError:
        return False


def field_profiles(game: str) -> list[str]:
    """Optional assets for battle_feedback_run. Never mix mounted and resting profiles."""
    return [folder for folder in ('Mods-AllForces', 'Mods')
            if os.path.isfile(os.path.join(game, folder, '.edf6vc_files.json'))
            and all(os.path.isfile(os.path.join(game, folder, 'MAP', 'AF_STEELTIDE.' + ext))
                    for ext in ('MAC', 'MAD', 'STREAM', 'FRINGE'))]


def check() -> int:
    sys.path.insert(0, os.path.join(ROOT, 'pylib'))
    import gamedir
    game = gamedir.find()
    stamp = gamedir.edf_stamp(game) if game else None
    gpu = subprocess.run(['powershell', '-NoProfile', '-Command', '(Get-CimInstance Win32_VideoController).Name -join ", "'],
                         capture_output=True, text=True, errors='replace').stdout.strip()
    tasks = subprocess.run(['tasklist', '/fi', 'imagename eq steam.exe'], capture_output=True, text=True,
                           errors='replace').stdout
    rows = [(bool(game), f'game: {game}'),
            (stamp == gamedir.EDF_STAMP, f'EDF.dll stamp: {stamp:#x}' if stamp else 'EDF.dll stamp: none'),
            (os.path.isfile(os.path.join(game or '', 'winmm.dll')), 'EDFModLoader (winmm.dll)'),
            (bool(game) and pack_installed(game), 'EDF6VehicleCrew installed'),
            (epic_services(), 'Epic Online Services (start EDF6 once from Steam, up to its main menu)'),
            ('steam.exe' in tasks.lower(), 'Steam running'),
            (not on_battery(), 'on mains power'),
            (bool(gpu), f'GPU: {gpu}'),
            (True, f'free on the game drive: {shutil.disk_usage(game or ROOT).free / 2**30:.0f} GB')]
    for ok, text in rows:
        print('OK     ' if ok else 'MISSING', text)
    if game:
        print('INFO    Steel Tide streaming files:', ', '.join(field_profiles(game)) or 'incomplete')
    return 0 if all(ok for ok, _ in rows) else 1


def main(argv: list[str]) -> int:
    if argv == ['check']:
        return check()
    if len(argv) == 2 and argv[0] in ('start', 'exec'):
        return (start if argv[0] == 'start' else exec_job)(os.path.abspath(argv[1]))
    print(__doc__)
    return 2


if __name__ == '__main__':
    for stream in (sys.stdout, sys.stderr):
        if stream is not None:
            stream.reconfigure(encoding='utf-8')
    sys.exit(main(sys.argv[1:]))
