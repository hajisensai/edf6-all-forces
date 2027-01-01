"""The in-game feedback box (src/feedback.cpp) in the real game, one command, muted, on a test laptop:

    python tests/autopilot/feedback_run.py OUT

A fake feedback site on 127.0.0.1 of the same machine takes the reports: with EDF6Autopilot loaded the plugin refuses the
real one. Two launches. The mission one: F10 opens the box over a running mission, text typed, closed and opened again in
another mission (left open over the change: the mouse goes back to that mission's; the draft is kept), sent to a 429 (the draft
is kept), sent again to a 201, then the game quit while a third report is being sent. The HQ one: the box over the HQ, sent
too. Send works only once the logs are listed ("FEEDBACK packed"), so the steps wait for that row. A made-up EDF6DirectNet.ini
and .log (the retired direct-link plugin's: nothing reads them) hold a passphrase and addresses that must not arrive. OUT gets a picture of every step, the received picture and logs, and
result.json; exit 0 only when every check passed. Look at the pictures once: text cut off, overlaps, the cursor.
"""
from __future__ import annotations

import argparse
import contextlib
import email.parser
import email.policy
import io
import json
import os
import re
import sys
import threading
import time
import zipfile
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import _paths_autopilot  # noqa: F401
import drive
import gamedir
import gamelease
import live_place

ROOT = Path(__file__).resolve().parents[2]
PLACE = tuple(f'{ROOT / "build/Mods/Plugins" / n}=Plugins/{n}' for n in live_place.DRIVE_PLUGINS)
SECRETS = ('seeded-passphrase', 'seeded-host.example.net', '203.0.113.77', '198.51.100.88', '2001:db8::77')
SEEDS = {
    'EDF6DirectNet.ini': f'[DirectNet]\r\nKey={SECRETS[0]}\r\nPublicAddress={SECRETS[1]}\r\nHostAddress={SECRETS[2]}\r\n',
    'EDF6DirectNet.log': f'[1] ==== EDF6DirectNet test ====\r\nclient {SECRETS[3]}:27015 [{SECRETS[4]}]:27015 {SECRETS[1]}\r\n',
}
THUMB = (780, 115, 1113, 302)    # feedback_box.h kThumb at 1280x720
THUMB_MOST = 24    # summed mean difference of three channels; the transparent thumbnails of 2027-01-01 measured 48.8 and 81.6
TEXT = '坦克卡在桥上。\n第二行 second line'
ID = 4711


def parts(content_type: str, body: bytes) -> dict:
    """{name: [(filename or None, bytes)]} of a multipart/form-data body."""
    message = email.parser.BytesParser(policy=email.policy.HTTP).parsebytes(
        b'Content-Type: ' + content_type.encode() + b'\r\n\r\n' + body)
    found: dict = {}
    for part in message.iter_parts():
        name = part.get_param('name', header='content-disposition')
        found.setdefault(name, []).append((part.get_filename(), part.get_payload(decode=True)))
    return found


class Site(ThreadingHTTPServer):
    """Answers with `plan`'s next: a status, or 'hang' (no answer while the game quits)."""
    daemon_threads = True

    def __init__(self) -> None:
        super().__init__(('127.0.0.1', 0), Handler)
        self.plan: list = []
        self.got: list[dict] = []
        self.done = threading.Event()

    @property
    def url(self) -> str:
        return f'http://127.0.0.1:{self.server_address[1]}'


class Handler(BaseHTTPRequestHandler):
    def do_POST(self) -> None:
        site: Site = self.server    # type: ignore[assignment]
        body = self.rfile.read(int(self.headers.get('Content-Length') or 0))
        what = site.plan.pop(0) if site.plan else 500
        site.got.append({'path': self.path, 'headers': dict(self.headers), 'status': what,
                         'parts': parts(self.headers.get('Content-Type', ''), body)})
        if what == 'hang':
            site.done.wait(60)
            return
        answer = json.dumps({'id': ID} if what == 201 else {'error': 'test'}).encode()
        self.send_response(what)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(answer)))
        self.end_headers()
        self.wfile.write(answer)

    def log_message(self, *_: object) -> None:
        pass


class Steps:
    def __init__(self, game: str, out: Path, site: Site, gate: drive.Gate) -> None:
        self.game, self.out, self.site, self.gate = game, out, site, gate
        self.checks: list[dict] = []
        self.since = len(self.log())

    def log(self) -> list[str]:
        return [r for r in drive.crew_rows(self.game) if 'FEEDBACK' in r]

    def check(self, name: str, ok: object, detail: object = '') -> bool:
        self.checks.append({'check': name, 'ok': bool(ok), 'detail': str(detail)[:300]})
        print('ok  ' if ok else 'FAIL', name, '' if ok else detail, flush=True)
        return bool(ok)

    def act(self, what, *args) -> None:  # noqa: ANN001, ANN002
        """Something done to the game: what row() waits for comes after it."""
        self.since = len(self.log())
        what(*args)

    def ask(self, text: str) -> None:
        self.act(self._ask, text)

    def press(self, key: str) -> None:
        self.act(drive.key, self.game, key, 200, self.gate)

    def _ask(self, text: str) -> None:
        drive.command(self.game, 'probe feedback ' + text, self.gate)
        end = time.time() + 15
        path = os.path.join(drive.plugins(self.game), drive.NAME + '.cmd')
        while time.time() < end and os.path.exists(path) and os.path.getsize(path):    # one command file at a time
            time.sleep(0.1)

    def row(self, pattern: str, seconds: float = 20, since: int | None = None) -> str:
        """The first of the plugin's FEEDBACK rows after the last act (or row number `since`) matching `pattern`, '' when
        none came. Looking uses no row up: what was asked or waited for before does not matter."""
        end = time.time() + seconds
        since = self.since if since is None else since
        while True:
            found = next((r for r in self.log()[since:] if re.search(pattern, r)), '')
            if found or time.time() >= end:
                return found
            time.sleep(0.25)

    def packed(self) -> bool:
        """The picture and logs of the box now open: packed since its open row, however long ago that was."""
        opened = [i for i, r in enumerate(self.log()) if 'FEEDBACK open:' in r]
        row = self.row('FEEDBACK packed', 60, opened[-1] if opened else self.since)
        return self.check('the picture and the logs are ready', 'packed: ok 1' in row, row)

    def mouse(self) -> str:
        """The game's own mouse state: 'free/shown', with '(kept)' while the box holds it."""
        found = re.search(r'mouse (\d+/\d+), mouse wanted \d+/\d+( \(kept\))?', self.state())
        return found[1] + (found[2] or '') if found else ''

    def state(self) -> str:
        since = len(self.log())
        self._ask('state')
        return self.row('FEEDBACK state:', since=since)

    def picture(self, name: str):  # noqa: ANN201 - PIL.Image
        img = drive.capture(self.gate.started.hwnd)
        small = img.resize((1280, 720))
        small.save(self.out / f'{name}.png')
        return small


def panel_difference(a, b) -> float:  # noqa: ANN001 - PIL.Image
    from PIL import ImageChops, ImageStat
    box = (140, 64, 1140, 656)    # feedback_box.h kPanel at 1280x720
    return sum(ImageStat.Stat(ImageChops.difference(a.convert('RGB').crop(box), b.convert('RGB').crop(box))).mean)


def escaped(text: str) -> str:
    return ''.join('\\n' if c == '\n' else c if ' ' <= c < '\x7f' else f'\\u{ord(c):04x}' for c in text)


def judge_report(s: Steps, got: dict, before, boxed, scene: str) -> None:  # noqa: ANN001
    from PIL import Image
    p = got['parts']
    s.check('posted to /api/exe-feedback', got['path'] == '/api/exe-feedback', got['path'])
    s.check('no Origin header', 'origin' not in {k.lower() for k in got['headers']})
    note = p.get('note', [(None, b'')])[0][1].decode('utf-8', 'replace').replace('\r\n', '\n')
    s.check('the text arrives whole', TEXT in note, note)
    client = p.get('client', [(None, b'')])[0][1].decode('utf-8', 'replace')
    s.check(f'client says in-game and the scene ({scene})', 'in-game' in client and f'scene {scene}' in client, client)
    logs = [f for f in p.get('logs', []) if f[0]]
    s.check('one log zip', len(logs) == 1, [f[0] for f in logs])
    if logs:
        (s.out / f'received-{scene}-logs.zip').write_bytes(logs[0][1])
        with zipfile.ZipFile(io.BytesIO(logs[0][1])) as z:
            names = z.namelist()
            s.check('the zip is sound', z.testzip() is None)
            texts = {n: z.read(n) for n in names}
        left = [(n, w) for n, data in texts.items() for w in SECRETS if w.encode() in data]
        s.check('no passphrase and no address in the zip', not left, left)
        address = re.compile(rb'(?<![\w.])(?!127\.|0\.0\.0\.0)\d{1,3}(?:\.\d{1,3}){3}:\d{2,5}')
        left = [(n, m[0]) for n, data in texts.items() if n.endswith(('.ini', '.log')) for m in address.finditer(data)]
        s.check('no other address with a port either', not left, left)
        seeded = texts.get('Plugins/EDF6DirectNet.ini', b'')
        s.check('it says they are set', seeded.count(b'=<set>') == 3, seeded)
        ours = ('edf6vehiclecrew', 'edf6autoturret', 'edf6coop', 'edf6multislot', 'edf6directnet', 'edf6clearloot',
                'edf6vehicleimpact', 'edf6autopilot')
        others = [n for n in names if n.startswith('Plugins/') and n[8:].split('.')[0].lower() not in ours]
        s.check("no other author's file", not others, others)
        s.check('the zip has the log, the ini and versions.txt', all(any(n.endswith(w) for n in names) for w in (
            'EDF6VehicleCrew.log', 'EDF6VehicleCrew.ini', 'versions.txt')), names)
    shots = [f for f in p.get('file', []) if f[0]]
    if s.check('one picture', len(shots) == 1, [f[0] for f in shots]):
        (s.out / (f'received-{scene}-' + os.path.basename(shots[0][0]))).write_bytes(shots[0][1])
        sent = Image.open(io.BytesIO(shots[0][1])).resize((1280, 720))
        near, far = panel_difference(sent, before), panel_difference(sent, boxed)
        s.check('the picture is the game without the box', near < far, f'{near:.1f} from the game, {far:.1f} from the box')
        from PIL import ImageChops, ImageStat
        small = sent.convert('RGB').resize((THUMB[2] - THUMB[0], THUMB[3] - THUMB[1]))
        apart = sum(ImageStat.Stat(ImageChops.difference(small, boxed.convert('RGB').crop(THUMB))).mean)
        print(f'thumbnail difference ({scene}): {apart:.1f}', flush=True)
        s.check('the thumbnail shows that picture', apart < THUMB_MOST, f'{apart:.1f}')


def mission_steps(s: Steps, result: dict):  # noqa: ANN201
    def go() -> None:
        try:
            time.sleep(12)
            s.ask('url ' + s.site.url)
            s.check('the fake site is set', s.row('FEEDBACK test server 127.0.0.1'))
            s.picture('1-mission')
            mouse = s.mouse()
            s.check('the state says how the mouse is', mouse and 'kept' not in mouse, mouse)
            s.press('79')
            opened = s.row('FEEDBACK open: a new draft')
            s.check('F10 opens it in the mission', 'scene mission' in opened, opened)
            s.packed()
            s.ask('text ' + escaped(TEXT))
            time.sleep(2)
            s.picture('2-typed')
            state = s.state()
            s.check('the game gets no input', 'held 1' in state, state)
            s.check('the mouse is free over the box', 'mouse 1/1' in state and '(kept)' in state, state)
            s.check('nothing is sent before Send', not s.site.got)
            s.ask('cancel')
            s.check('it closes', s.row('FEEDBACK closed'))
            time.sleep(1)
            s.check('the input is given back', 'held 0' in s.state())
            after = s.mouse()
            s.check('the mouse is as before', after == mouse, f'{mouse} then {after}')
            s.ask('open')               # left open over the mission change
            s.check('the draft is kept', s.row('FEEDBACK open: the kept draft'))
            s.packed()
            seen = len(drive.rows(s.game))
            drive.command(s.game, drive.next_command('RM015', 1), s.gate)
            end, how = time.time() + 420, None
            while time.time() < end and not (how := drive.entry_outcome(drive.rows(s.game)[seen:], 1)):
                time.sleep(1)
            if not s.check('the next mission runs', how and how[0] == 'entered', how):
                return
            time.sleep(15)
            s.picture('3-next-mission')
            s.ask('cancel')
            s.check('it closes in the next mission', s.row('FEEDBACK closed'))
            time.sleep(1)
            after = s.mouse()
            s.check("the mouse is a mission's again", after == mouse, f'{mouse} then {after}')
            s.ask('open')
            s.check('the draft is kept in the next mission', s.row('FEEDBACK open: the kept draft'))
            s.packed()
            state = s.state()
            s.check('its text too', f'characters {len(TEXT)}' in state, state)
            # the first mission's picture is the kept one: a new draft for the picture's check
            s.ask('clear')
            s.ask('cancel')
            s.row('FEEDBACK closed')
            time.sleep(1.5)
            before = s.picture('4-before')
            s.ask('open')
            s.check('a new draft after an emptied one', s.row('FEEDBACK open: a new draft'))
            s.packed()
            s.ask('text ' + escaped(TEXT))
            time.sleep(2)
            boxed = s.picture('5-before-send')
            shown = panel_difference(before, boxed)
            s.check('the box is drawn', shown > 15, f'{shown:.1f}')
            s.site.plan[:] = [429, 201, 'hang']
            s.ask('send')
            failed = s.row('FEEDBACK result: failed', 60)
            s.check('a 429 is said', 'http 429' in failed, failed)
            time.sleep(1)
            s.picture('6-refused')
            state = s.state()
            s.check('the draft is kept after it', 'phase failed' in state and f'characters {len(TEXT)}' in state
                    and 'picture 1/1' in state, state)
            s.ask('send')
            sent = s.row('FEEDBACK result: sent', 60)
            s.check('sent again, the number shown', f'id {ID}' in sent, sent)
            time.sleep(1)
            s.picture('7-sent')
            if s.check('two posts', len(s.site.got) == 2, len(s.site.got)):
                judge_report(s, s.site.got[1], before, boxed, 'mission')
            s.ask('cancel')
            s.row('FEEDBACK closed')
            time.sleep(1)
            s.ask('open')
            s.check('a new draft after a sent one', s.row('FEEDBACK open: a new draft'))
            s.packed()
            s.ask('text quit while sending')
            time.sleep(1)
            s.ask('send')
            end = time.time() + 30
            while time.time() < end and len(s.site.got) < 3:
                time.sleep(0.2)
            s.check('a third is on its way as the game quits', len(s.site.got) == 3, len(s.site.got))
            result['finished'] = True
        except Exception as e:  # noqa: BLE001 - said in the result
            s.check('no exception', False, repr(e))
    return go


def hq_steps(s: Steps, result: dict):  # noqa: ANN201
    def go() -> None:
        try:
            time.sleep(12)
            s.ask('url ' + s.site.url)
            before = s.picture('8-hq')
            mouse = s.mouse()
            s.press('79')
            opened = s.row('FEEDBACK open')
            s.check('F10 opens it in the HQ', 'scene hq' in opened, opened)
            s.packed()
            s.ask('text ' + escaped(TEXT))
            time.sleep(2)
            boxed = s.picture('9-hq-box')
            s.check('nothing is sent before Send', not s.site.got)
            s.site.plan[:] = [201]
            s.ask('send')
            sent = s.row('FEEDBACK result: sent', 60)
            s.check('sent from the HQ', f'id {ID}' in sent, sent)
            if s.check('one post', len(s.site.got) == 1, len(s.site.got)):
                judge_report(s, s.site.got[0], before, boxed, 'hq')
            s.press('79')
            s.check('F10 closes it', s.row('FEEDBACK closed'))
            time.sleep(1)
            s.picture('10-hq-after')
            after = s.mouse()
            s.check('the mouse is as before', after == mouse, f'{mouse} then {after}')
            result['finished'] = True
        except Exception as e:  # noqa: BLE001
            s.check('no exception', False, repr(e))
    return go


class Tee(io.StringIO):
    def write(self, text: str) -> int:
        sys.__stdout__.write(text)
        return super().write(text)


def session(game: str, out: Path, name: str, steps, hq: bool) -> list[dict]:  # noqa: ANN001
    site, gate, result = Site(), drive.Gate(), {'finished': False}
    threading.Thread(target=site.serve_forever, daemon=True).start()
    s, said = Steps(game, out, site, gate), Tee()
    seeds = []
    for file, text in SEEDS.items():
        path = out / f'seed-{file}'
        path.write_bytes(text.encode())
        seeds.append(f'{path.resolve()}=Plugins/{file}')
    try:
        with contextlib.redirect_stdout(said):
            rc = drive.run(game, 'RM015', 1, 900, str(out / f'autopilot-{name}.log'), place=PLACE + tuple(seeds),
                           ini=('Feedback=1', 'FeedbackKey=0x79'), during=steps(s, result), gate=gate, hq=hq,
                           calls_upload=False)
        s.check('every step ran', result['finished'])
        s.check('the run is clean (started, silent, all put back)', rc == 0, rc)
        quit_s = re.search(r'quit observation ([\d.]+) s, process alive=(\w+)', said.getvalue())
        s.check('the game quits within 45 s', quit_s and quit_s[2] == 'False' and float(quit_s[1]) < 45, quit_s and quit_s[0])
        (out / f'feedback-{name}.log').write_text('\n'.join(s.log()), encoding='utf-8')
    finally:
        site.done.set()
        site.shutdown()
    return [{**c, 'session': name} for c in s.checks]


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('out', type=Path, help='a new folder for the pictures and result.json')
    ap.add_argument('--only', choices=('mission', 'hq'), help='one of the two launches')
    ns = ap.parse_args(argv)
    ns.out.mkdir(parents=True, exist_ok=True)
    game, checks = gamedir.find_or_dev(), []
    with gamelease.lease(game, 'feedback_run'), drive.test_mount(game):
        if ns.only != 'hq':
            checks += session(game, ns.out, 'mission', mission_steps, False)
        if ns.only != 'mission':
            checks += session(game, ns.out, 'hq', hq_steps, True)
    bad = [c for c in checks if not c['ok']]
    (ns.out / 'result.json').write_text(json.dumps({'pass': not bad, 'checks': checks}, ensure_ascii=False, indent=1),
                                        encoding='utf-8')
    print(f'FEEDBACK {"PASS" if not bad else "FAIL"}: {len(checks) - len(bad)}/{len(checks)} checks')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(live_place.run(main, __file__))
