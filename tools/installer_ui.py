"""The installer's window: tools/installer.py opens it when the exe is double-clicked (no mode, no --console, a
console to read from). A native window of the installer's own (pywebview on Windows' WebView2 runtime: the
installer's title and icon, no address bar or tabs; never a browser), its page tools/installer_page/ inlined
into one HTML string, and the page calls Python straight through pywebview's js_api bridge (Api): no local
HTTP server, no port, no token.

Every console menu item runs as it does in the console, in a child of this process (installer.py --ui-child
--lang L MODE): its output streams into the page (Api.task_output, polled), and the page's input line answers
its prompts (ask() reads the child's stdin; closing it is the console's "just Enter": cancel). One task at a
time; the window does not close while one runs (closing it would leave a hidden install writing the game).

The feedback page (Api.feedback_*): the logs zip (testhub.collect, bounded), the machine id (a salted SHA-256 of
MachineGuid), the installer's version, Windows and EDF.dll / plugin stamps, a note and screenshots; every file is
listed before it goes. With a tester's account it goes to /api/report with a test case and a result, without one
to the anonymous /api/exe-feedback (testhub.py).

No WebView2 runtime: no fallback to a browser or to MSHTML; one line in the console, a message box saying so,
and run_window returns None: installer.py goes on with the console menu (--console always gets that menu).
"""
from __future__ import annotations

import codecs
import ctypes
from http.client import HTTPException
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import traceback
from typing import Any, Callable, NamedTuple

import allforces_launch
import compact_cpk
import gamedir
import installer_update
import testhub
from i18n import lang, languages, parse, set_lang, take_lang_arg, tr
from installer_page_text import page_texts

HERE = os.path.dirname(os.path.abspath(__file__))
PAGE_DIR = 'installer_page'            # tools/installer_page; build_release.py bundles it under this name
PAGE_FILES = ('index.html', 'style.css', 'app.js', 'workshop.js', 'workshop.css')
# The installer window's main action cards; feedback is the window's own tab.
MODES = ('install', 'uninstall', 'check')
OUTPUT_KEEP = 4 << 20                  # characters of a task's output kept for the page (an install prints far less)
# WebView2 (Evergreen runtime, beta, dev, canary): pywebview's own test (webview/platforms/winforms.py _is_chromium),
# done first so its fallback to MSHTML is never reached.
WEBVIEW2_CLIENTS = ('{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}', '{2CD8A007-E189-409D-A2C8-9AF4EF3C72AA}',
                    '{0D50BFEC-CD6A-4F9A-964C-C7416E3ACB10}', '{65C35B14-6C1D-4122-AC46-7148CC9D6497}')
WEBVIEW2_MIN = (86, 0, 622, 0)
WEBVIEW2_URL = 'https://go.microsoft.com/fwlink/p/?LinkId=2124703'
CREATE_NO_WINDOW = 0x08000000


def page_dir() -> str:
    """The page's folder: in PyInstaller's bundle (_MEIPASS, where build_release.window_args puts it), else beside
    this file. Keyed on the bundle itself, like pylib/edf6native.path."""
    base = getattr(sys, '_MEIPASS', None)
    return os.path.join(base, PAGE_DIR) if base else os.path.join(HERE, PAGE_DIR)


def page_html(folder: str | None = None) -> str:
    """index.html with style.css and app.js put in its <style> / <script> placeholders: one string for the window
    (WebView2's NavigateToString), nothing served."""
    folder = folder or page_dir()
    html, css, js = (Path(folder, n).read_text(encoding='utf-8') for n in PAGE_FILES[:3])
    if 'id="view-maps"' in html:
        js += '\n' + Path(folder, 'workshop.js').read_text(encoding='utf-8')
        css += '\n' + Path(folder, 'workshop.css').read_text(encoding='utf-8')
    if '</script' in js.lower() or '</style' in css.lower():
        raise ValueError('the page script / style must not close its own element')
    for mark in ('/*STYLE*/', '/*SCRIPT*/'):
        if html.count(mark) != 1:
            raise ValueError(f'index.html: {mark} must appear once')
    return html.replace('/*STYLE*/', css).replace('/*SCRIPT*/', js)


def _version(text: str) -> tuple[int, ...]:
    try:
        return tuple(int(p) for p in str(text).split('.'))
    except ValueError:
        return ()


def webview2_version(read=None) -> str | None:  # noqa: ANN001 - read(hive, path) -> pv or None; a test's registry
    """The installed WebView2 runtime's version (86.0.622.0 or newer), else None. `read` defaults to the registry:
    HKCU, then HKLM's 32-bit view (where the 64-bit Windows installer puts it) and HKLM itself."""
    if read is None:
        read = _read_pv
    for key in WEBVIEW2_CLIENTS:
        for hive, path in (('HKCU', rf'SOFTWARE\Microsoft\EdgeUpdate\Clients\{key}'),
                           ('HKLM', rf'SOFTWARE\WOW6432Node\Microsoft\EdgeUpdate\Clients\{key}'),
                           ('HKLM', rf'SOFTWARE\Microsoft\EdgeUpdate\Clients\{key}')):
            pv = read(hive, path)
            if pv and _version(pv) >= WEBVIEW2_MIN:
                return str(pv)
    return None


def _read_pv(hive: str, path: str) -> str | None:
    try:
        import winreg
        root = winreg.HKEY_CURRENT_USER if hive == 'HKCU' else winreg.HKEY_LOCAL_MACHINE
        with winreg.OpenKey(root, path, 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY) as k:
            return str(winreg.QueryValueEx(k, 'pv')[0])
    except (ImportError, OSError):
        return None


def child_command(mode: str, code: str) -> list[str]:
    """A menu item's child: the frozen exe itself, or this checkout's installer.py under the same Python."""
    if mode not in MODES:
        raise ValueError(f'mode {mode!r}')
    head = [sys.executable] if getattr(sys, 'frozen', False) else [sys.executable, os.path.join(HERE, 'installer.py')]
    return head + ['--ui-child', '--lang', code, mode]


class Task:
    """A menu item running in its child: its output (stdout and stderr, UTF-8) gathered as it comes, its prompts
    answered through its stdin."""

    def __init__(self, mode: str, cmd: list[str], env: dict[str, str]) -> None:
        self.mode = mode
        self.code: int | None = None
        self._text: list[str] = []
        self._size = 0
        self._dropped = 0
        self._lock = threading.Lock()
        self._proc = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                      env=env, creationflags=CREATE_NO_WINDOW if os.name == 'nt' else 0)
        self._reader = threading.Thread(target=self._read, name=f'task-{mode}', daemon=True)
        self._reader.start()

    def _append(self, text: str) -> None:
        with self._lock:
            self._text.append(text)
            self._size += len(text)
            while self._size > OUTPUT_KEEP and len(self._text) > 1:   # the oldest output goes first
                self._size -= len(self._text[0])
                self._dropped += 1
                del self._text[0]

    def _read(self) -> None:
        decoder = codecs.getincrementaldecoder('utf-8')('replace')
        out = self._proc.stdout
        assert out is not None
        while True:
            chunk = out.read1(65536)   # type: ignore[attr-defined]
            if not chunk:
                break
            text = decoder.decode(chunk)
            if text:
                self._append(text)
        out.close()
        tail = decoder.decode(b'', final=True)
        if tail:
            self._append(tail)
        self.code = self._proc.wait()
        if self._proc.stdin is not None and not self._proc.stdin.closed:   # the child is gone: nothing reads it now
            try:
                self._proc.stdin.close()
            except OSError:
                pass

    @property
    def running(self) -> bool:
        return self.code is None

    def output(self, since: int) -> dict[str, Any]:
        """The output after piece `since` (pieces counted from the start, the dropped ones too)."""
        with self._lock:
            start = max(since - self._dropped, 0)
            return {'text': ''.join(self._text[start:]), 'next': self._dropped + len(self._text),
                    'running': self.running, 'code': self.code, 'mode': self.mode}

    def send(self, line: str, secret: bool = False) -> None:
        """One answer to the child's prompt; echoed into the output (a password as stars), as a console would."""
        stdin = self._proc.stdin
        if stdin is None or stdin.closed or not self.running:
            raise testhub.HubError(tr('任务没有在等输入', 'the task is not waiting for input'))
        line = line.replace('\r', ' ').replace('\n', ' ')
        # echoed before the child can read it: the reader thread appends the child's reply as soon as it comes, so an
        # echo after the write could land behind that reply (tests/test_installer_ui.py saw 'got:...' then the stars)
        self._append(('*' * len(line) if secret else line) + '\n')
        stdin.write((line + '\n').encode('utf-8'))
        stdin.flush()

    def end_input(self) -> None:
        """Close the child's stdin: every prompt from now on reads end of file, ask()'s '' (the console's cancel)."""
        stdin = self._proc.stdin
        if stdin is not None and not stdin.closed:
            stdin.close()

    def cancel(self) -> None:
        """Force-stop the running child process tree (including multiprocessing workers on Windows)."""
        if not self.running:
            return
        self._append('\n' + tr('[已手动中止任务]', '[Task aborted by user]') + '\n')
        pid = self._proc.pid
        if os.name == 'nt' and pid:
            try:
                subprocess.run(['taskkill', '/F', '/T', '/PID', str(pid)],
                               stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               creationflags=CREATE_NO_WINDOW, timeout=5)
                return
            except (OSError, subprocess.SubprocessError):
                pass
        try:
            self._proc.terminate()
        except OSError:
            pass

    def wait(self, timeout: float | None = None) -> int | None:
        self._reader.join(timeout)
        return self.code


def _launch_update(exe: Path, env: dict[str, str], game: str | None = None, channel: str | None = None) -> None:
    # A new console is the normal double-click entry point, and a fresh bootloader extracts the new build.
    child_env = {**env, 'PYINSTALLER_RESET_ENVIRONMENT': '1', 'EDF6_SETUP_LANG': lang()}
    if game:
        child_env['EDF6_DIR'] = game
    if channel in ('stable', 'debug'):
        child_env['EDF6_SETUP_CHANNEL'] = channel
    subprocess.Popen([str(exe), '--lang', lang()], cwd=exe.parent, env=child_env, creationflags=subprocess.CREATE_NEW_CONSOLE)


class _FeedbackPreview(NamedTuple):
    number: int
    game: str
    bundle: testhub.Feedback
    crash: str  # the banner key only if its actual dump is in the displayed bundle
    account: str
    source: testhub.FeedbackSource


class Api:
    """What the page calls (window.pywebview.api.<name>): public methods only; the state stays in _ names (pywebview
    exposes an object's public attributes to the page too). Each returns plain JSON; a failure is {'error': text}."""

    def __init__(self, build: str = '', env: dict[str, str] | None = None,
                 shipped: Callable[[], dict[str, bytes]] | None = None) -> None:
        self._build = build
        self._shipped_fn = shipped   # this installer's plugin DLLs (installer.shipped_dlls): what a launch must find
        self._shipped: dict[str, bytes] | None = None
        self._env = env if env is not None else os.environ
        self._task: Task | None = None
        self._game: str | None = None
        self._feedback: _FeedbackPreview | None = None
        self._preview_number = 0
        self._window: Any = None
        self._maximized = False
        self._close_blocked = False
        self._release: installer_update.Release | None = None
        self._updating = False
        self._launch_state = 'idle'
        self._launch_error = ''
        self._archive_progress = ''
        self._shot_tmp: str | None = None
        self._lock = threading.Lock()

    # ---- helpers (not exposed: leading underscore)

    def _guard(self, fn, *args):  # noqa: ANN001, ANN202
        try:
            return fn(*args)
        except testhub.HubError as e:
            return {'error': str(e)}
        except Exception as e:   # the page shows it; the trace goes to the console the developer runs it from
            traceback.print_exc()
            return {'error': f'{type(e).__name__}: {e}'}

    def _game_dir(self) -> str | None:
        return self._game or gamedir.find()

    def _channel(self) -> str:
        ch = (self._env.get('EDF6_SETUP_CHANNEL') or '').strip().lower()
        if ch in ('stable', 'debug'):
            return ch
        return 'debug' if '-build.' in (self._build or '') else 'stable'

    def _shipped_dlls(self) -> dict[str, bytes]:
        if self._shipped is None:
            if self._shipped_fn is None:
                raise testhub.HubError(tr('这个安装器不知道自己带的插件：不能核对已装版本。',
                                          'This installer does not know its own plugins: cannot check the installed build.'))
            try:
                self._shipped = self._shipped_fn()
            except SystemExit as e:   # installer.plugin_files: the shipped DLLs missing (a source run before build.cmd)
                raise testhub.HubError(str(e)) from None
        return self._shipped

    def _stale(self, game: str) -> bool:
        """The installed All Forces is another build than this installer's (a launch would run that one). Its own
        plugins unreadable counts as stale too: the launch is refused then, the page offers the install that says why."""
        if not game or not allforces_launch.is_installed(game):
            return False
        try:
            return bool(allforces_launch.stale_plugins(game, self._shipped_dlls()))
        except testhub.HubError:
            return True

    def _shot_dir(self) -> str:
        if not self._shot_tmp:
            self._shot_tmp = tempfile.mkdtemp(prefix='edf6-shots-')
        return self._shot_tmp

    # ---- page

    def info(self) -> dict[str, Any]:
        game = self._game_dir() or ''
        with self._lock:
            lstate = self._launch_state
            # A refresh while Steam starts, or while the installer child
            # is working, must not interpret our own mount as abandoned.
            if game and lstate == 'idle' and not (self._task and self._task.running):
                try:
                    if allforces_launch.recover(game, wait=False):
                        self._forget_feedback()
                except OSError:
                    pass  # The explicit install/launch action reports the conflict.
        # the page's texts and the languages to pick from, in the language in use (installer_page_text.py)
        return {'lang': lang(), 'texts': page_texts(), 'languages': languages(), 'build': self._build, 'channel': self._channel(), 'game': game,
                'modes': list(MODES), 'site': testhub.SITE, 'recent_crash': testhub.recent_crash(game),
                'af_installed': allforces_launch.is_installed(game), 'af_stale': self._stale(game),
                'launch_state': lstate, 'archives': compact_cpk.status(game)}

    def launch_status(self) -> dict[str, Any]:
        with self._lock:
            return {'state': self._launch_state, 'error': self._launch_error, 'progress': self._archive_progress}

    def optimize_archives(self, enabled: bool, game: str) -> dict[str, Any]:
        def go():
            if type(enabled) is not bool or not game or game != self._game_dir():
                raise ValueError(tr('游戏目录变化，请重新载入', 'Game directory changed. Please reload.'))
            state = 'packing' if enabled else 'unpacking'

            def idle():
                self._require_idle_game()
                if allforces_launch.is_mounted(game):
                    raise ValueError(tr('请先退出游戏', 'Close EDF6 first.'))

            def progress(i, total, name, checking):
                label = tr('校验', 'Verifying') if checking else tr('处理', 'Processing')
                with self._lock:
                    self._archive_progress = f'{i}/{total} · {label} {name}'

            def worker():
                try:
                    compact_cpk.optimize(game, enabled, idle, progress)
                except Exception as exc:
                    with self._lock:
                        self._launch_error = str(exc) or type(exc).__name__
                finally:
                    with self._lock:
                        self._archive_progress = ''
                        self._launch_state = 'idle'

            with self._lock:
                if self._launch_state != 'idle' or self._updating or (self._task and self._task.running):
                    raise testhub.HubError(tr('请先结束游戏或安装任务', 'Close EDF6 or wait for installation.'))
                if game != self._game_dir():
                    raise testhub.HubError(tr('游戏目录变化，请重新载入', 'Game directory changed. Please reload.'))
                if not allforces_launch.is_installed(game) and enabled:
                    raise ValueError(tr('请先安装全军出击', 'Install All Forces first.'))
                self._launch_state = state
                self._launch_error = ''
                try:
                    threading.Thread(target=worker, daemon=False).start()
                except Exception:
                    self._launch_state = 'idle'
                    raise
            return {'state': state}
        return self._guard(go)

    def launch_allforces(self) -> dict[str, Any]:
        def go():
            game = self._game_dir()
            if not game:
                raise testhub.HubError(tr('没有找到游戏目录：先点「更改游戏目录」', 'Game folder not found: pick it first.'))
            shipped = self._shipped_dlls()
            with self._lock:
                if self._launch_state != 'idle':
                    raise testhub.HubError(tr('全军出击已在启动或运行中。', 'All Forces is already launching or running.'))
                if self._updating or (self._task is not None and self._task.running):
                    raise testhub.HubError(tr('已有任务在运行，请等它结束后再启动游戏。', 'Wait for the current task to finish first.'))
                if (Path(allforces_launch.plugins_dir(game)) / 'EDF6MapEditor.backup.json').exists():
                    import mission_editor
                    self._require_idle_game()
                    mission_editor.recover(game)
                self._forget_feedback()
                self._launch_state = 'mounting'
                self._launch_error = ''

            def worker() -> None:
                try:
                    def on_state(s: str) -> None:
                        with self._lock:
                            if s == 'restoring':
                                self._forget_feedback()
                            self._launch_state = s
                    allforces_launch.launch_and_wait(game, on_state=on_state, shipped=shipped)
                except Exception as e:
                    with self._lock:
                        self._launch_error = str(e)
                finally:
                    with self._lock:
                        self._launch_state = 'idle'

            threading.Thread(target=worker, daemon=True).start()
            return {'state': 'mounting'}
        return self._guard(go)

    def dismiss_crash(self, key: str = '') -> dict[str, Any]:
        return self._guard(lambda: (testhub.acknowledge_crash(str(key or '')), {'ok': True})[1])

    def set_language(self, code: str) -> dict[str, Any]:
        return self._guard(lambda: (set_lang(code), self.info())[1])

    def window_minimize(self) -> dict[str, Any]:
        if self._window is not None:
            self._window.minimize()
        return {'ok': True}

    def window_toggle_maximize(self) -> dict[str, Any]:
        if self._window is not None:
            if self._maximized:
                self._window.restore()
                self._maximized = False
            else:
                self._window.maximize()
                self._maximized = True
        return {'maximized': self._maximized}

    def window_close(self) -> dict[str, Any]:
        if self._window is None:
            return {'ok': True}
        if self._on_closing() is False:
            return {'blocked': True}
        self._window.destroy()
        return {'ok': True}

    def installer_update_check(self, channel: str | None = None) -> dict[str, Any]:
        """Called asynchronously on startup or when switching channels. Offline PCs keep the ordinary window."""
        target_ch = channel if channel in ('stable', 'debug') else self._channel()
        if not getattr(sys, 'frozen', False):
            return {'available': False}
        try:
            current_dir = Path(sys.executable).resolve().parent
            launcher_root_env = (self._env.get('EDF6_SETUP_ROOT') or '').strip()
            if not launcher_root_env and not installer_update.standalone(current_dir):
                return {'available': False}
            allow_switch = target_ch != self._channel()
            release = installer_update.newest(self._build, channel=target_ch, allow_channel_switch=allow_switch,
                                              managed_env=self._env)
        except (OSError, ValueError, HTTPException):
            return {'available': False}
        if release is None:
            return {'available': False}
        with self._lock:
            self._release = release
        return {'available': True, 'build': release.build, 'size': release.size, 'channel': release.channel}

    def installer_update_download(self) -> dict[str, Any]:
        def go():
            with self._lock:
                release = self._release
                if not release or self._launch_state != 'idle' or self._updating or (self._task and self._task.running):
                    raise testhub.HubError(tr('当前无法开始更新，请稍后再试', 'An update cannot start now. Try again later.'))
                self._updating = True
            try:
                beside = Path(sys.executable).resolve().parent
                launcher_root_env = (self._env.get('EDF6_SETUP_ROOT') or '').strip()
                launcher_root = Path(launcher_root_env) if launcher_root_env else None
                # One hold of the download lock until the new folder is active and the old ones are cleaned up.
                with installer_update.holding(installer_update.downloads_of(beside, launcher_root)):
                    exe = (installer_update.download(release, beside, launcher_root=launcher_root)
                           if launcher_root is not None
                           else installer_update.download(release, beside))
                    try:
                        _launch_update(exe, self._env, self._game, release.channel)
                    except OSError:
                        if launcher_root is None:
                            installer_update.discard(exe, beside)
                        raise
                    if launcher_root is not None:
                        installer_update.activate_launcher_store(launcher_root, release, exe)
                    else:
                        installer_update.activate(exe)
                with self._lock:
                    self._release = None
                if self._window is not None:
                    threading.Timer(0.4, self._window.destroy).start()
                return {'path': str(exe)}
            finally:
                with self._lock:
                    self._updating = False
        return self._guard(go)

    def pick_game(self) -> dict[str, Any]:
        """A folder dialog; the folder counts when it holds EDF6.exe and Root.cpk. Children get it as EDF6_DIR."""
        def go():
            import webview
            picked = self._window.create_file_dialog(webview.FileDialog.FOLDER)
            if not picked:
                return {'game': self._game_dir() or ''}
            path = os.path.normpath(picked[0] if isinstance(picked, (list, tuple)) else picked)
            if not gamedir.is_game(path):
                raise testhub.HubError(tr('这个目录里没有 EDF6.exe 和 Root.cpk', 'that folder has no EDF6.exe and Root.cpk'))
            with self._lock:
                self._game = path
                self._forget_feedback()
            return {'game': path}
        return self._guard(go)

    def workshop(self, action: str, data: dict) -> dict[str, Any]:
        """Fixed operations only. A shared plan can never choose a filesystem destination."""
        def go():
            if action == 'config':
                import launcher_config
                with self._lock:
                    self._check_workshop(data)
                    return launcher_config.edit(self._game_dir(), data['plugin'], data.get('changes', {}), data.get('revision', ''))
            import mission_editor
            if action in ('apply', 'restore'):
                with self._lock:
                    self._check_workshop(data)
                    self._require_idle_game()
                    return mission_editor.apply(self._game_dir(), data['plan'] if action == 'apply' else None)
            if action in ('catalog', 'scene'):
                game = self._game_dir()
                if not game:
                    raise ValueError(tr('请先选择游戏目录', 'Choose the game directory first.'))
                return mission_editor.catalog_data(game) if action == 'catalog' else mission_editor.scene(game, data['site'])
            return mission_editor.library(action, data)
        return self._guard(go)

    def _require_idle_game(self) -> None:
        import modfiles
        process = subprocess.run(['tasklist', '/FI', f'IMAGENAME eq {modfiles.PROCESS}', '/NH'],
                                 capture_output=True, check=True, timeout=8, creationflags=CREATE_NO_WINDOW)
        if modfiles.PROCESS.lower().encode() in process.stdout.lower() or modfiles.steam_running_app() == modfiles.STEAM_APP:
            raise ValueError(tr('请先退出游戏', 'Close EDF6 first.'))

    def _check_workshop(self, data: dict) -> None:
        game = self._game_dir()
        if not game or game != data.get('game'):
            raise ValueError(tr('游戏目录变化，请重新载入', 'Game directory changed. Please reload.'))
        if self._launch_state != 'idle' or self._updating or (self._task and self._task.running) or allforces_launch.is_mounted(game):
            raise ValueError(tr('请先结束游戏或安装任务', 'Close EDF6 or wait for installation.'))

    # ---- the console menu's items

    def start_task(self, mode: str) -> dict[str, Any]:
        def go():
            with self._lock:
                if self._launch_state != 'idle':
                    raise testhub.HubError(tr('全军出击正在运行，请先退出游戏', 'All Forces is running; close the game first'))
                if self._updating or (self._task is not None and self._task.running):
                    raise testhub.HubError(tr('已有任务在运行，等它结束', 'a task is already running; wait for it to end'))
                env = dict(self._env)
                env['EDF6_ISOLATED_PROFILE'] = '1'
                if self._game:
                    env['EDF6_DIR'] = self._game   # gamedir.candidates(): the folder picked in the window first
                self._forget_feedback()
                self._task = Task(mode, child_command(mode, lang()), env)
                self._close_blocked = False
                return {'mode': mode, 'next': 0}
        return self._guard(go)

    def task_output(self, since: int = 0) -> dict[str, Any]:
        task = self._task
        if task is None:
            return {'text': '', 'next': 0, 'running': False, 'code': None, 'mode': '', 'close_blocked': False}
        out = task.output(int(since))
        out['close_blocked'] = self._close_blocked
        return out

    def task_input(self, text: str, secret: bool = False) -> dict[str, Any]:
        def go():
            if self._task is None:
                raise testhub.HubError(tr('没有任务在运行', 'no task is running'))
            self._task.send(str(text), bool(secret))
            return {'ok': True}
        return self._guard(go)

    def task_end_input(self) -> dict[str, Any]:
        def go():
            if self._task is not None:
                self._task.end_input()
            return {'ok': True}
        return self._guard(go)

    def task_cancel(self) -> dict[str, Any]:
        def go():
            if self._task is not None:
                self._task.cancel()
            return {'ok': True}
        return self._guard(go)

    # ---- feedback

    def _forget_feedback(self) -> None:
        # Held only for state transitions. A collection still reading the
        # old tree cannot publish after a switch or a newer request, even
        # if the game and installer version strings have not changed.
        self._preview_number += 1
        self._feedback = None

    def _feedback_ready(self) -> bool:
        return (self._launch_state in ('idle', 'running') and not self._updating
                and not (self._task and self._task.running))

    def feedback_prepare(self, crash_key: str = '') -> dict[str, Any]:
        """Replace the preview even on failure. Only the bundle shown to the player may be sent."""
        def go():
            with self._lock:
                self._forget_feedback()
                number = self._preview_number
                if not self._feedback_ready():
                    raise testhub.feedback_conflict()
            game = self._game_dir()
            if not game:
                raise testhub.HubError(tr('没有找到游戏目录：先点「选择游戏目录」', 'game folder not found: pick it first'))
            source = testhub.feedback_source(game)
            crash = testhub.recent_crash(game) if crash_key else None
            fb = testhub.prepare_feedback(game, self._build)
            # A rejected/oversize dump may still appear in dumps.txt. Its
            # name in that explanation does not constitute an attachment.
            included = bool(crash and crash['key'] == crash_key and
                            any(name == 'crash/' + crash['file'] and size > 0 for name, size in fb.entries))
            hub = testhub.saved_hub()
            account: dict[str, Any] | None = None
            if hub is not None:
                account = {'user': hub.user, 'cases': [], 'error': ''}
                try:
                    st = hub.get_json('/api/state')
                    account['cases'] = [{'id': c['id'], 'title': str(c['title'])} for c in st.get('cases', [])
                                        if c.get('status') != 'closed']
                except testhub.HubError as e:
                    account['error'] = str(e)
            source.check()
            shown = _FeedbackPreview(number, game, fb, crash_key if included else '', hub.user if hub else '', source)
            with self._lock:
                if self._preview_number != number or not self._feedback_ready():
                    raise testhub.feedback_conflict()
                self._feedback = shown
            return {'preview': number, 'included_crash': shown.crash,
                    'game': game, 'machine': fb.machine, 'version': fb.version, 'client': fb.client,
                    'logs_name': fb.logs_name, 'logs_size': len(fb.logs), 'entries': [list(e) for e in fb.entries],
                    'account': account, 'limits': {'shots': testhub.FEEDBACK_FILES - 1, 'shots_bytes': testhub.FEEDBACK_SHOTS}}
        return self._guard(go)

    def feedback_add_screenshots(self, current: list | None = None) -> dict[str, Any]:
        """A file dialog for pictures; the picked ones added to `current`, all checked (count, kind, size)."""
        def go():
            import webview
            picked = self._window.create_file_dialog(
                webview.FileDialog.OPEN, allow_multiple=True,
                file_types=(tr('图片', 'Pictures') + ' (*.png;*.jpg;*.jpeg;*.webp;*.bmp;*.gif)',))
            return self._shots(list(current or []) + list(picked or []))
        return self._guard(go)

    def feedback_check_screenshots(self, paths: list) -> dict[str, Any]:
        return self._guard(self._shots, list(paths or []))

    def _shots(self, paths: list[str]) -> dict[str, Any]:
        seen: list[str] = []
        for p in paths:
            p = os.path.normpath(str(p))
            if p not in seen:
                seen.append(p)
        checked = testhub.compress_screenshots(seen, self._shot_dir())
        return {'shots': [{'path': p, 'name': os.path.basename(p), 'size': s} for p, s in checked]}

    def _same_source(self, preview: _FeedbackPreview) -> bool:
        try:
            preview.source.check()
            if self._game_dir() != preview.game:
                return False
        except (OSError, testhub.HubError):
            return False
        with self._lock:
            return self._preview_number == preview.number and self._feedback_ready()

    def _shown_feedback(self, number: int) -> _FeedbackPreview:
        with self._lock:
            preview = self._feedback
        if not preview:
            raise testhub.HubError(tr('先收集日志', 'collect the logs first'))
        if number != preview.number:
            raise testhub.HubError(tr('请重新收集日志并核对附件。', 'Recollect the logs and review the attachments.'))
        if not self._same_source(preview):
            with self._lock:
                if self._feedback is preview:
                    self._forget_feedback()
            raise testhub.feedback_conflict()
        return preview

    def feedback_show_logs(self, preview: int) -> dict[str, Any]:
        """The logs zip written to a temporary folder and that folder opened: the player can look inside first."""
        def go():
            fb = self._shown_feedback(preview).bundle
            folder = tempfile.mkdtemp(prefix='edf6-feedback-')
            path = os.path.join(folder, fb.logs_name)
            with open(path, 'wb') as f:
                f.write(fb.logs)
            os.startfile(folder)  # type: ignore[attr-defined]
            return {'path': path}
        return self._guard(go)

    def feedback_send(self, note: str, shots: list | None = None, as_tester: bool = False,
                      case_id: Any = None, result: str = 'new', preview: int = 0) -> dict[str, Any]:
        def go():
            hub = testhub.saved_hub() if as_tester else None
            shown = self._shown_feedback(preview)
            fb = shown.bundle
            if as_tester and hub is None:
                raise testhub.HubError(tr('还没有登录测试员账号', 'no tester account logged in'))
            if as_tester and hub and shown.account != hub.user:
                raise testhub.HubError(tr('请重新收集日志并核对附件。', 'Recollect the logs and review the attachments.'))
            res = result if result in {v[0] for v in testhub.RESULTS.values()} else 'new'
            cid = int(case_id) if str(case_id or '').isdigit() else None
            # Reserve exactly this preview without holding a lock over
            # compression, account lookup or any network operation.
            with self._lock:
                if self._feedback is not shown or not self._feedback_ready():
                    raise testhub.feedback_conflict()
                self._feedback = None
            try:
                rid = testhub.send_feedback(fb, str(note or ''), [str(p) for p in (shots or [])], hub, cid, res)
            except Exception:
                if self._same_source(shown):
                    with self._lock:
                        if self._preview_number == shown.number:
                            self._feedback = shown  # still the exact packet the player saw
                raise
            if shown.crash and self._same_source(shown):
                # A newer crash during preview or upload still needs its own
                # prompt. Never turn a completed send into another upload if
                # the dump directory disappears during this last check.
                try:
                    current = testhub.recent_crash(shown.game)
                    if current and current['key'] == shown.crash and self._same_source(shown):
                        testhub.acknowledge_crash(shown.crash)
                except OSError:
                    traceback.print_exc()
            return {'id': rid}
        return self._guard(go)

    def account_login(self, user: str, password: str) -> dict[str, Any]:
        def go():
            if not user or not password:
                raise testhub.HubError(tr('账号和密码都要填', 'account and password both needed'))
            hub = testhub.login(str(user), str(password))
            return {'user': hub.user}
        return self._guard(go)

    # ---- the window

    def _on_closing(self) -> bool:
        """The window's close: refused while a task or All Forces session runs (so vanilla Mods restores cleanly)."""
        with self._lock:
            if self._launch_state != 'idle' or self._updating or (self._task is not None and self._task.running):
                self._close_blocked = True
                return False
            return True


def _message_box(text: str, title: str) -> None:
    try:
        ctypes.windll.user32.MessageBoxW(None, text, title, 0x30)   # MB_ICONWARNING
    except (AttributeError, OSError):
        pass


def refuse(reason: str) -> None:
    """No window: the console's line and a message box, then installer.py's console menu."""
    print(tr('[installer] 无法打开安装器窗口：{reason}；改用控制台菜单。',
             '[installer] cannot open the installer window: {reason}; '
             'using the console menu.').format(reason=reason), flush=True)
    _message_box(tr('安装器窗口需要 Microsoft Edge WebView2 运行时（Windows 10 / 11 一般已自带）'
                    '。\n\n原因：{reason}\n\n可以从 {WEBVIEW2_URL} 安装后重新打开安装器。\n现在先在控制台窗口里用文字菜单（所有功能都在）'
                    '。',
                    'The installer window needs the Microsoft Edge WebView2 Runtime '
                    '(Windows 10 / 11 usually has it).\n\nReason: {reason}\n\nInstall '
                    'it from {WEBVIEW2_URL} and open the installer again.\nFor '
                    'now the console window has the text menu (everything is '
                    'there).').format(reason=reason, WEBVIEW2_URL=WEBVIEW2_URL),
                 tr('EDF6 全军出击 安装器', 'EDF6 All Forces installer'))


def _hide_console() -> None:
    """The console window the double-click opened, hidden once the window is up (one started from a command prompt,
    which other processes share, stays). A onefile exe's console holds its bootloader and itself."""
    try:
        kernel32 = ctypes.windll.kernel32
        hwnd = kernel32.GetConsoleWindow()
        if not hwnd:
            return
        pids = (ctypes.c_uint32 * 8)()
        if kernel32.GetConsoleProcessList(pids, 8) <= (2 if getattr(sys, 'frozen', False) else 1):
            ctypes.windll.user32.ShowWindow(hwnd, 0)   # SW_HIDE
    except (AttributeError, OSError):
        pass


def run_window(argv: list[str], build: str = '', shipped: Callable[[], dict[str, bytes]] | None = None) -> int | None:
    """The window, until it is closed (0); None when it cannot open (refuse said why): the console menu follows."""
    had_lang_arg = any(a == '--lang' or a.startswith('--lang=') for a in argv)
    take_lang_arg(argv)
    if not had_lang_arg:
        env_lang = parse(os.environ.get('EDF6_SETUP_LANG', ''))
        if env_lang:
            set_lang(env_lang)
    if getattr(sys, 'frozen', False) and os.environ.get('EDF6_SETUP_MANAGED') != '1':
        try:
            newer = installer_update.installed(build, Path(sys.executable).resolve().parent)
            if newer:
                _launch_update(newer, os.environ)
                return 0
        except OSError:
            pass   # This still-working installer opens if Windows refuses to start the newer copy.
    version = webview2_version()
    if not version:
        refuse(tr('没有安装 WebView2 运行时', 'the WebView2 Runtime is not installed'))
        return None
    try:
        import webview
        from webview.platforms import winforms   # pywebview's engine choice, made on import
    except Exception as e:   # pythonnet / .NET Framework missing or broken: the same refusal, with its reason
        refuse(f'{type(e).__name__}: {e}')
        return None
    if getattr(winforms, 'renderer', '') != 'edgechromium':
        refuse(tr('pywebview 没有选用 WebView2（{p0}）',
                  'pywebview did not pick WebView2 ({p0})').format(p0=getattr(winforms, 'renderer', '?')))
        return None
    api = Api(build, shipped=shipped)
    title = tr('EDF6 全军出击启动器', 'EDF6 All Forces Launcher') + (f' {build}' if build else '')
    window = webview.create_window(
        title, html=page_html(), js_api=api, width=1100, height=760, min_size=(820, 560),
        frameless=True, easy_drag=False, resizable=True, background_color='#090e15',
    )
    api._window = window
    window.events.closing += api._on_closing
    window.events.shown += _hide_console
    webview.start(gui='edgechromium', private_mode=True)
    return 0


def check_package() -> str:
    """installer.py --check-package's part (build_release.py runs it in the frozen exe, from an empty folder): the
    page inlines from the bundle, and pywebview's WebView2 engine module loads with its assemblies through pythonnet
    (Python.Runtime, WinForms, Microsoft.Web.WebView2.Core / WinForms, the interop DLL) - all without a window."""
    import importlib
    import importlib.util
    html = page_html()
    assert 'pywebview.api' in html and '/*SCRIPT*/' not in html and '/*STYLE*/' not in html
    import webview
    base = os.path.dirname(webview.__file__)
    for rel in (('lib', 'Microsoft.Web.WebView2.Core.dll'), ('lib', 'Microsoft.Web.WebView2.WinForms.dll'),
                ('lib', 'WebBrowserInterop.x64.dll'), ('js', 'api.js'), ('js', 'finish.js')):
        assert os.path.isfile(os.path.join(base, *rel)), f'pywebview {"/".join(rel)} not bundled'
    importlib.import_module('webview.platforms.edgechromium')   # import clr + AddReference of the WebView2 assemblies
    assert importlib.util.find_spec('webview.platforms.winforms') is not None
    return 'window=1'
