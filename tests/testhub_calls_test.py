"""Offline D3D11 call submission and download against a loopback test site."""
import hashlib
import http.client
import io
import json
import os
import tempfile
import threading
import time
import unittest
import warnings
import zipfile
from contextlib import redirect_stdout
from email import policy
from email.parser import BytesParser
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from unittest.mock import patch

import testhub


SESSION = '01dc7a3b5e9f1200'
MEMBER = f'calls-{SESSION}-02.json'
ARCHIVE = f'd3d-calls-{SESSION}.zip'
ANON = 'a1234567890bcdef'
PUBLIC_MEMBER = f'calls-{ANON}-02.json'
MONTH = '2026-12'
TITLE = '[d3d-calls] D3D11 调用记录 ' + MONTH
DEV = dict(role='dev', private_calls=True)
HEALTH = dict(deviceVersion=5, contextVersion=4, presentHook=True, vptrLost=0, lostThreads=0, lostRows=0,
              unresolvedFrames=0, missedSegments=0, droppedRows=0, droppedCalls=0, lost=[['device', 'CreateBuffer', 7]])
ROW = [0, 'context', 'Draw', 1, 18075123, -2, 0, 140233, 2190, 1533210, 40122]
RECORD = dict(format=1, plugin='6.7.0', build='abc1234567+dirty', edf='678CCB46', session=SESSION, segment=2,
              phase='mission', content=0, mission=12, final=True, seconds=121.4, frames=7012, mode=2,
              sampleInterval=64, tscHz=3417600000, emptyTicks=38, health=HEALTH, presentThread=0,
              modules=[['EDF.dll', '678CCB46'], ['other-1.dll', '000000AB']], rows=[ROW])


def archive_name(session, data):
    return f'd3d-calls-{session}-{hashlib.sha256(data).hexdigest()[:12]}.zip'


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def do_GET(self):
        data = self.rfile.read(int(self.headers.get('Content-Length', 0)))
        self.server.requests.append((self.command, self.path, self.headers, data))
        status, reply = self.server.replies.pop(0) if self.server.replies else (500, {})
        if not status:
            self.close_connection = True
            return
        payload = reply if isinstance(reply, bytes) else json.dumps(reply).encode()
        self.send_response(status)
        if status == 302:
            self.send_header('Location', '/redirect')
        self.send_header('Content-Length', str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    do_POST = do_GET


def multipart(request):
    _, _, headers, body = request
    prefix = f'Content-Type: {headers["Content-Type"]}\r\n\r\n'.encode()
    message = BytesParser(policy=policy.default).parsebytes(prefix + body)
    return [(part.get_param('name', header='content-disposition'), part.get_filename(),
             part.get_payload(decode=True)) for part in message.iter_parts()]


class CallsTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix=f'testhub-calls-{os.getpid()}-')
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.file = self.root / MEMBER
        self.file.write_bytes(json.dumps(RECORD).encode())
        self.paths = [str(self.file)]
        self.out = self.root / 'hub'
        server = HTTPServer(('127.0.0.1', 0), Handler)
        self.addCleanup(server.server_close)
        self.requests = server.requests = []
        self.replies = server.replies = []
        thread = threading.Thread(target=server.serve_forever, args=(0.01,), daemon=True)
        thread.start()
        self.addCleanup(thread.join)
        self.addCleanup(server.shutdown)
        self.hub = testhub.Hub('local-tester', 'fake-password', site=f'http://127.0.0.1:{server.server_port}')
        # CONFIG and the Hub constructor's default site were bound before setUp.
        for mock in (patch.dict(os.environ, {'APPDATA': temp.name, 'EDF6_TESTHUB_AUTH': 'local-tester:fake-password',
                                             'NO_PROXY': '127.0.0.1', 'no_proxy': '127.0.0.1'}),
                     patch.object(testhub, 'CONFIG', str(self.root / 'EDF6AllForces' / 'testhub.json')),
                     patch.object(testhub.secrets, 'token_hex', return_value=ANON),
                     patch.object(testhub, 'Hub', return_value=self.hub),
                     patch.object(time, 'gmtime', return_value=time.struct_time((2026, 12, 31, 23, 59, 59, 3, 365, 0)))):
            mock.start()
            self.addCleanup(mock.stop)

    def test_ignore_same_title_from_before_role_change(self):
        name = testhub.calls_zip(self.paths)[0]
        public = dict(id=1, author=self.hub.user, note=TITLE, dev_only=0, files=[dict(id=4, name=name)])
        private = dict(id=2, author=self.hub.user, note=TITLE, dev_only=1, files=[])
        self.replies.extend([(200, dict(me=DEV, reports=[public, private])), (200, dict(id=2, files=1)),
                             (200, dict(reports=[public, private]))])
        self.assertEqual(testhub.push_calls(self.hub, self.paths), (2, name))
        self.assertEqual(multipart(self.requests[1])[0], ('report_id', None, b'2'))
        self.assertEqual(testhub.pull_calls(self.hub, str(self.out), MONTH), [])
        self.assertEqual([r[1] for r in self.requests], ['/api/state', '/api/report/append', '/api/reports?since=0'])

    def test_no_upload_without_private_server_and_receipt(self):
        self.replies.append((200, dict(me=dict(role='dev'), reports=[])))
        with self.assertRaisesRegex(testhub.HubError, 'private'):
            testhub.push_calls(self.hub, self.paths)
        self.assertEqual([r[1] for r in self.requests], ['/api/state'])
        for receipt in (dict(id=2), dict(id=3, dev_only=0)):
            self.requests.clear()
            self.replies.extend([(200, dict(me=DEV, reports=[])), (200, receipt)])
            with self.assertRaisesRegex(testhub.HubError, 'private'):
                testhub.push_calls(self.hub, self.paths)
            self.assertEqual([r[1] for r in self.requests], ['/api/state', '/api/report'])
            self.assertFalse(any(data and b'filename=' in data for _, _, _, data in self.requests))

    def test_monthly_report(self):
        expected = archive_name(ANON, testhub.calls_zip(self.paths)[1])
        other = dict(id=1, author='other', dev_only=1, note=TITLE)
        similar = dict(id=2, author=self.hub.user, dev_only=1, note=TITLE + ' extra')
        reports = [other, similar]
        own = [dict(id=i, author=self.hub.user, dev_only=1, note=TITLE + '\n说明') for i in (12, 8)]
        self.replies.extend([(200, dict(me=DEV, reports=reports)), (200, dict(id=8, dev_only=1)), (200, dict(ok=True)),
                             (200, dict(id=8, files=1)), (200, dict(me=DEV, reports=reports + own)), (200, dict(id=8, files=1))])
        output = io.StringIO()
        with redirect_stdout(output), patch.object(self.hub, 'request', wraps=self.hub.request) as send:
            self.assertTrue(testhub.submit_calls(self.paths))
            self.assertEqual(testhub.push_calls(self.hub, self.paths), (8, expected))
        self.assertEqual(output.getvalue(), f'D3D11 calls: submitted to report #8 as {expected}\n')
        self.assertEqual([call.kwargs['timeout'] for call in send.call_args_list], [60] * 6)
        self.assertEqual([(method, path) for method, path, _, _ in self.requests], [
            ('GET', '/api/state'), ('POST', '/api/report'), ('POST', '/api/report_status'),
            ('POST', '/api/report/append'), ('GET', '/api/state'), ('POST', '/api/report/append')])
        self.assertTrue(all(headers['Authorization'] == self.hub.auth for _, _, headers, _ in self.requests))
        self.assertEqual(multipart(self.requests[1]), [
            ('result', None, b'info'), ('note', None, (TITLE + '\n每个附件是一局自动测试的调用记录。').encode()),
            ('version', None, b'6.7.0'), ('source', None, b'web')])
        self.assertEqual(self.requests[2][2].get_content_type(), 'application/json')
        self.assertEqual(json.loads(self.requests[2][3]), dict(report_id=8, status='closed'))
        name, data = testhub.calls_zip(self.paths)
        for index in (3, 5):
            self.assertEqual(multipart(self.requests[index]), [('report_id', None, b'8'), ('file', name, data)])
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            self.assertEqual(archive.namelist(), [PUBLIC_MEMBER])
            public = dict(RECORD, session=ANON)
            self.assertEqual(archive.read(PUBLIC_MEMBER), json.dumps(public, sort_keys=True, separators=(',', ':')).encode())
            self.assertEqual(archive.getinfo(PUBLIC_MEMBER).date_time, (1980, 1, 1, 0, 0, 0))
            self.assertEqual(archive.getinfo(PUBLIC_MEMBER).compress_type, zipfile.ZIP_DEFLATED)

    def test_report_round_trip(self):
        raw = json.dumps(RECORD, indent=2).replace('Draw', r'\u0044raw')
        self.file.write_text(raw, encoding='utf-8')
        original = self.file.read_bytes()
        name, data = testhub.calls_zip(self.paths)
        self.assertEqual(name, archive_name(ANON, data))
        dest, = testhub._unpack_calls(data, self.root / ANON, ANON)
        self.assertNotEqual(Path(dest).read_bytes(), self.file.read_bytes())
        self.assertEqual(json.loads(Path(dest).read_bytes()), dict(RECORD, session=ANON))
        self.assertEqual(self.file.read_bytes(), original)

        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            self.assertEqual(json.loads(archive.read(PUBLIC_MEMBER)), dict(json.loads(raw), session=ANON))

    def test_steam_id_session_is_local_and_repeat_is_recognised(self):
        private = '0110000100000001'
        files = {}
        for i in (1, 2):
            path = self.root / f'calls-{private}-{i:02}.json'
            files[path] = json.dumps(dict(RECORD, session=private, segment=i)).encode()
            path.write_bytes(files[path])
        paths = list(map(str, files))
        own = dict(id=8, author=self.hub.user, dev_only=1, note=TITLE)
        expected = archive_name(ANON, testhub.calls_zip(paths)[1])
        sent = dict(own, files=[dict(id=4, name=expected)])
        self.replies.extend([(200, dict(me=DEV, reports=[own])), (200, dict(id=8, files=1)),
                             (200, dict(me=DEV, reports=[sent]))])
        self.assertEqual(testhub.push_calls(self.hub, paths), (8, expected))
        testhub.secrets.token_hex.assert_called_once_with(8)
        testhub.secrets.token_hex.return_value = 'b' * 16
        self.assertEqual(testhub.push_calls(self.hub, paths[::-1]), (8, expected))
        self.assertEqual([r[1] for r in self.requests], ['/api/state', '/api/report/append', '/api/state'])
        self.assertNotIn(private.encode(), self.requests[1][3])
        _, name, data = multipart(self.requests[1])[-1]
        self.assertEqual(name, expected)
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            self.assertEqual(archive.namelist(), [f'calls-{ANON}-01.json', PUBLIC_MEMBER])
            for member in archive.namelist():
                self.assertEqual(json.loads(archive.read(member))['session'], ANON)
                self.assertNotIn(private.encode(), archive.read(member))
        self.assertEqual({path: path.read_bytes() for path in files}, files)

    def test_build_limits_reject_steam_id(self):
        for build in ('unknown', '123456789a', 'abcdef12345+dirty', 'abcdef123456+dirty'):
            self.file.write_bytes(json.dumps(dict(RECORD, build=build)).encode())
            with zipfile.ZipFile(io.BytesIO(testhub.calls_zip(self.paths)[1])) as archive:
                self.assertEqual(json.loads(archive.read(archive.namelist()[0]))['build'], build)
        for build in ('0110000100000001', '0110000100000001+dirty', 'a' * 13, 'a' * 9, 'unknown+dirty'):
            self.file.write_bytes(json.dumps(dict(RECORD, build=build)).encode())
            with self.subTest(build=build), self.assertRaises(testhub.HubError):
                testhub.calls_zip(self.paths)
        self.assertEqual(self.requests, [])

    def test_module_allowlist(self):
        modules = [[name.upper(), '678CCB46'] for name in testhub._CALLS_MODULES]
        self.file.write_bytes(json.dumps(dict(RECORD, modules=modules)).encode())
        name, data = testhub.calls_zip(self.paths)
        self.assertEqual(name, archive_name(ANON, data))

    def check_failure(self, status):
        self.requests.clear()
        self.replies.append((status, {'error': 'local-tester\nfake-password ' + self.hub.auth}))
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertFalse(testhub.submit_calls(self.paths))
        self.assertEqual(len(self.requests), 1)
        self.assertEqual(len(output.getvalue().splitlines()), 1)
        self.assertIn(f'); kept at {self.root}', output.getvalue())
        self.assertNotIn('fake-password', output.getvalue())
        self.assertNotIn(self.hub.user, output.getvalue())
        self.assertNotIn(self.hub.auth, output.getvalue())
        self.assertTrue(self.file.is_file())
        return output.getvalue()

    def test_failures(self):
        for status in (401, 500, 302, 0):
            with self.subTest(status=status):
                self.check_failure(status)
        begin = http.client.HTTPResponse.begin

        def timeout(response):
            # Use the server's immediate disconnect as a deterministic read timeout.
            try:
                begin(response)
            except http.client.RemoteDisconnected as e:
                raise TimeoutError from e

        with patch.object(http.client.HTTPResponse, 'begin', timeout):
            self.assertIn('TimeoutError', self.check_failure(0))

    def test_tester_account_sends_nothing(self):
        self.replies.append((200, dict(me=dict(role='tester'), reports=[dict(id=8, author=self.hub.user, dev_only=1, note=TITLE)])))
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertFalse(testhub.submit_calls(self.paths))
        self.assertEqual([r[:2] for r in self.requests], [('GET', '/api/state')])
        self.assertEqual(self.requests[0][3], b'')
        self.assertIn('not submitted (not a developer account)', output.getvalue())

    def test_no_account(self):
        del os.environ['EDF6_TESTHUB_AUTH']
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertFalse(testhub.submit_calls([]))
            self.assertFalse(testhub.submit_calls(self.paths))
        self.assertEqual(output.getvalue(), f'D3D11 calls: not submitted (no EDF6_TESTHUB_AUTH); kept at {self.root}\n')
        self.assertEqual(self.requests, [])

    def test_validation_before_network(self):
        for change in (dict(format=2), dict(format=True), dict(extra='no'),
                       dict(build='C:\\Users\\name'), dict(build='x' * 129), dict(plugin=7), dict(health={'a/b': 1}),
                       dict(health=dict(lost=[['context', 'line\nline', 1]])), dict(rows=[[0, 'name@host']]),
                       *(dict(modules=[[name, '678CCB46']]) for name in ('x/y', 'x\\y', 'x:y'))):
            with self.subTest(change=change):
                self.file.write_bytes(json.dumps({**RECORD, **change}).encode())
                with self.assertRaises(testhub.HubError):
                    testhub.push_calls(self.hub, self.paths)
        self.file.write_bytes(b'{')
        with self.assertRaises(testhub.HubError):
            testhub.push_calls(self.hub, self.paths)
        self.file.write_bytes(json.dumps(RECORD).encode())
        with patch.object(testhub, 'CALLS_ZIP_MAX', 32), self.assertRaises(testhub.HubError):
            testhub.push_calls(self.hub, self.paths)
        self.assertEqual(self.requests, [])

    def test_duplicate_keys_and_constants(self):
        raw = json.dumps(RECORD)
        for bad in (raw.replace('"build":', r'"build":"C:\\Users\\hidden","\u0062uild":'),
                    raw.replace('"lost":', r'"lost":"D:\\private","lost":'),
                    *(raw.replace('121.4', token) for token in ('NaN', 'Infinity', '-Infinity'))):
            with self.subTest(record=bad):
                self.file.write_bytes(bad.encode())
                with self.assertRaisesRegex(testhub.HubError, 'invalid record JSON'):
                    testhub.push_calls(self.hub, self.paths)
        self.file.write_bytes(raw.replace('121.4', '1e400').encode())
        with self.assertRaises(testhub.HubError):
            testhub.push_calls(self.hub, self.paths)
        self.assertEqual(self.requests, [])

    def test_count_mode_and_segment_limits(self):
        paths = []
        for segment, phase in ((1, 'boot'), (256, 'menu')):
            record = dict(RECORD, build='unknown', phase=phase, segment=segment, content=-1, mission=-1,
                          mode=1, tscHz=0, emptyTicks=0, frames=0, seconds=0, presentThread=-1,
                          health=dict(HEALTH, presentHook=False, lost=[]), modules=[],
                          rows=[[63, 'device', 'CreateFence', -1, 0xffffffff, -3, 0, 1, 0, 0, 0]])
            file = self.root / f'calls-{SESSION}-{segment:02}.json'
            file.write_bytes(json.dumps(record).encode())
            paths.append(str(file))
        name, data = testhub.calls_zip(paths)
        self.assertEqual(name, archive_name(ANON, data))
        for segment in (0, 257):
            file = self.root / f'calls-{SESSION}-{segment:02}.json'
            file.write_bytes(json.dumps(dict(RECORD, segment=segment)).encode())
            with self.assertRaises(testhub.HubError):
                testhub.calls_zip([str(file)])

    def test_exact_fields_and_limits(self):
        steam_id = 76561198000000001
        bad = [dict(RECORD, **change) for change in (
            dict(plugin='6.7.0-player'), dict(build='private'), dict(edf='FFFFFFFF'), dict(session='a' * 16),
            dict(segment=3), dict(final=1), dict(phase='other'), dict(seconds=True), dict(sampleInterval=63),
            dict(presentThread=64), dict(tscHz=steam_id), dict(frames=steam_id), dict(mission=steam_id),
            dict(modules=[*RECORD['modules'], ['private.dll', 'ABCDEF12']]),
            dict(modules=[*RECORD['modules'], ['other-76561198000000001.dll', 'ABCDEF12']]),
            dict(modules=[*RECORD['modules'], ['D3D11.dll', 'ABCDEF12', 42]]),
            dict(modules=[*RECORD['modules'], ['D3D11.dll', '0000000G']]),
            dict(rows=[ROW + [123]]), dict(rows=[ROW[:-1]]),
        )]
        bad.extend({k: v for k, v in RECORD.items() if k != key} for key in RECORD)
        bad.extend(dict(RECORD, health={k: v for k, v in HEALTH.items() if k != key}) for key in HEALTH)
        bad.extend(dict(RECORD, health=dict(HEALTH, **change)) for change in (
            dict(player='Alice'), dict(player=steam_id), dict(lostRows=steam_id), dict(deviceVersion=6),
            dict(presentHook=1), dict(lost=[['device', 'Draw', 1]]), dict(lost=[['context', 'Draw', steam_id]]),
            dict(lost=[['context', 'Draw', 1, 2]]), dict(lost=[['device', 'CreateBuffer', False]]),
        ))
        for col, value in enumerate((64, 'device', 'notAMethod', 2, 2**32, -4, 1, True, -1, steam_id, steam_id)):
            bad.append(dict(RECORD, rows=[ROW[:col] + [value] + ROW[col+1:]]))
        for record in bad:
            with self.subTest(record=record):
                self.file.write_bytes(json.dumps(record).encode())
                with self.assertRaises(testhub.HubError):
                    testhub.push_calls(self.hub, self.paths)
        self.assertEqual(self.requests, [])

    def test_session_boundaries(self):
        last = self.root / f'calls-{SESSION}-255.json'
        last.write_bytes(json.dumps(dict(RECORD, segment=255)).encode())
        other = self.root / 'calls-abcdef0123456789-00.json'
        other.write_bytes(json.dumps(dict(RECORD, session='abcdef0123456789', segment=0)).encode())
        with self.assertRaises(testhub.HubError):
            testhub.calls_zip([str(self.file), str(other)])
        with self.assertRaises(testhub.HubError):
            testhub.calls_zip([str(self.file), str(self.file)])
        (self.root / (MEMBER + '.tmp')).write_bytes(b'unfinished')
        with patch.object(testhub, 'submit_calls', side_effect=[False, True]) as submit:
            self.assertEqual(testhub.main(['calls', 'push', str(self.root)]), 1)
        self.assertEqual([call.args[0] for call in submit.call_args_list],
                         [[str(self.file), str(last)], [str(other)]])

    def test_supplement_and_repeat(self):
        first = self.root / f'calls-{SESSION}-01.json'
        first.write_bytes(json.dumps(dict(RECORD, segment=1)).encode())
        report = dict(id=8, author=self.hub.user, dev_only=1, note=TITLE, files=[])
        archives = []
        for paths in ([str(first)], [str(first), str(self.file)]):
            self.replies.extend([(200, dict(me=DEV, reports=[report])), (200, dict(id=8, files=1))])
            rid, name = testhub.push_calls(self.hub, paths)
            self.assertEqual(rid, 8)
            self.assertEqual(self.requests[-1][1], '/api/report/append')
            _, sent, data = multipart(self.requests[-1])[-1]
            self.assertEqual((sent, name), (archive_name(ANON, data),) * 2)
            archives.append(data)
            report['files'].append(dict(id=len(archives), name=name))
        self.assertNotEqual(report['files'][0]['name'], report['files'][1]['name'])
        self.replies.append((200, dict(me=DEV, reports=[report])))
        self.assertEqual(testhub.push_calls(self.hub, paths[::-1]), (8, name))
        self.assertEqual([r[1] for r in self.requests].count('/api/report/append'), 2)
        self.replies.extend([(200, dict(reports=[report])), (200, archives[0]), (200, archives[1]),
                             (200, dict(reports=[report]))])
        files = testhub.pull_calls(self.hub, str(self.out), None)
        self.assertEqual([json.loads(Path(p).read_bytes())['segment'] for p in files], [1, 2])
        self.assertEqual(len(list(self.out.rglob('calls-*.json'))), 2)
        self.assertEqual(testhub.pull_calls(self.hub, str(self.out), None), [])

    def test_conflicting_segment_is_listed(self):
        a, data = testhub.calls_zip(self.paths)
        self.file.write_bytes(json.dumps(dict(RECORD, frames=9999)).encode())
        b, changed = testhub.calls_zip(self.paths)
        report = dict(author=self.hub.user, dev_only=1, note=TITLE, files=[dict(id=1, name=a), dict(id=2, name=b)])
        self.replies.extend([(200, dict(reports=[report])), (200, data), (200, changed)])
        with self.assertRaisesRegex(testhub.HubError, 'conflicting segments.*' + PUBLIC_MEMBER):
            testhub.pull_calls(self.hub, str(self.out), None)
        saved, = self.out.rglob('calls-*.json')
        self.assertEqual(json.loads(saved.read_bytes())['frames'], RECORD['frames'])

    def test_skip_local_aliases(self):
        self.assertEqual(testhub._calls_alias(SESSION), ANON)
        public = self.root / PUBLIC_MEMBER
        public.write_bytes(json.dumps(dict(RECORD, session=ANON)).encode())
        with patch.object(testhub, 'submit_calls') as submit, redirect_stdout(io.StringIO()) as output:
            self.assertEqual(testhub._push_calls_paths([str(public)]), 0)
            submit.assert_not_called()
            self.assertIn('skipped 1', output.getvalue())
            self.assertEqual(testhub._push_calls_paths([str(self.root)]), 0)
            submit.assert_called_once_with(self.paths)

    def test_pull_checks_digest_and_ignores_old_name(self):
        name, data = testhub.calls_zip(self.paths)
        report = dict(author=self.hub.user, dev_only=1, note=TITLE, files=[dict(id=1, name=ARCHIVE), dict(id=2, name=name)])
        self.replies.extend([(200, dict(reports=[report])), (200, data + b'changed')])
        with self.assertRaisesRegex(testhub.HubError, 'ZIP digest mismatch'):
            testhub.pull_calls(self.hub, str(self.out), None)
        self.assertEqual([r[1] for r in self.requests], ['/api/reports?since=0', '/file/2'])
        self.assertEqual(list(self.out.iterdir()), [])

    def test_pull(self):
        data = io.BytesIO()
        with zipfile.ZipFile(data, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('../x.json', b'unsafe')
            archive.writestr('../' + MEMBER, b'unsafe')
            archive.writestr(f'calls-{SESSION}-00.json', b'x' * ((8 << 20) + 1))
            archive.writestr(MEMBER, b'opaque')
        name = archive_name(SESSION, data.getvalue())
        reports = dict(reports=[
            dict(author=self.hub.user, dev_only=1, note=TITLE + ' extra', files=[dict(id=1, name=name)]),
            dict(author=self.hub.user, dev_only=1, note=testhub.CALLS_TITLE + '2026-11', files=[dict(id=2, name=name)]),
            dict(author=self.hub.user, dev_only=1, note=TITLE + '\n说明',
                 files=[dict(id=3, name='../' + name), dict(id=4, name=name)])])
        self.replies.extend([(200, reports), (200, data.getvalue()), (200, reports)])
        dest = self.out / name[len('d3d-calls-'):-4] / MEMBER
        self.assertEqual(testhub.pull_calls(self.hub, str(self.out), MONTH), [str(dest)])
        self.assertEqual(dest.read_bytes(), b'opaque')
        self.assertEqual([p for p in self.out.rglob('*') if p.is_file()], [dest])
        self.assertFalse((self.root / 'x.json').exists())
        self.assertEqual(testhub.pull_calls(self.hub, str(self.out), None), [])
        self.assertEqual([r[1] for r in self.requests], ['/api/reports?since=0', '/file/4', '/api/reports?since=0'])

    def test_pull_total_limit(self):
        data = io.BytesIO()
        chunk = b'x' * (8 << 20)
        with zipfile.ZipFile(data, 'w', zipfile.ZIP_DEFLATED) as archive:
            for i in range(9):
                archive.writestr(f'calls-{SESSION}-{i:02}.json', chunk)
        report = dict(author=self.hub.user, dev_only=1, note=TITLE, files=[dict(id=7, name=archive_name(SESSION, data.getvalue()))])
        self.replies.extend([(200, dict(reports=[report])), (200, data.getvalue())])
        with self.assertRaisesRegex(testhub.HubError, '64 MiB'):
            testhub.pull_calls(self.hub, str(self.out), None)
        self.assertEqual(list(self.out.iterdir()), [])

    def test_pull_skips_bad_archives_and_player_reports(self):
        def packed(session, *names):
            data = io.BytesIO()
            with zipfile.ZipFile(data, 'w') as archive:
                for name in names:
                    archive.writestr(name, b'good')
            return archive_name(session, data.getvalue()), data.getvalue()

        twice, good = 'b' * 16, 'c' * 16
        with warnings.catch_warnings():
            warnings.simplefilter('ignore', UserWarning)   # the duplicate name is the case under test
            repeated = packed(twice, *[f'calls-{twice}-00.json'] * 2)
        archives = [(archive_name(SESSION, b'not a zip'), b'not a zip'), repeated, packed(good, f'calls-{good}-00.json')]
        self.replies.extend([(200, dict(reports=[
            dict(author=self.hub.user, dev_only=1, note=TITLE, machine_id='player',
                 files=[dict(id=1, name=archive_name('d' * 16, b'player'))]),
            dict(author=self.hub.user, dev_only=1, note=TITLE, machine_id='',
                 files=[dict(id=i, name=name) for i, (name, _) in enumerate(archives, 2)])])),
            *((200, data) for _, data in archives)])
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertEqual(testhub.main(['calls', 'pull', '--out', str(self.out)]), 1)
        self.assertEqual([p.name for p in self.out.iterdir()], [archives[-1][0][len('d3d-calls-'):-4]])
        self.assertEqual([r[1] for r in self.requests][1:], ['/file/2', '/file/3', '/file/4'])
        self.assertIn(f'1 new file(s) saved, 2 archive(s) skipped ({SESSION}: BadZipFile; {twice}: FileExistsError)',
                      output.getvalue())

    def test_daily_pull(self):
        report = dict(note=TITLE, author=self.hub.user, dev_only=1, files=[], result='info', case_id=None, machine_id='')
        reports = dict(reports=[dict(report, id=5, machine_id='player'),
                                dict(report, id=6, author='tester', files=[dict(id=42, name=ARCHIVE)]),
                                dict(report, id=7, note=TITLE + ' extra'), dict(report, id=8)])
        _, data = testhub.calls_zip(self.paths)
        self.replies.append((200, reports))
        self.assertEqual(testhub.pull_calls(self.hub, str(self.out), None), [])
        self.assertEqual([r[1] for r in self.requests], ['/api/reports?since=0'])
        self.replies.extend([(200, reports), (200, data)])
        output = io.StringIO()
        with redirect_stdout(output):
            testhub._pull(self.hub, 3, str(self.out))
        self.assertTrue((self.out / 'report-5' / 'report.json').is_file())
        self.assertTrue((self.out / 'report-6' / 'report.json').is_file())
        self.assertEqual((self.out / 'report-6' / ARCHIVE).read_bytes(), data)
        self.assertTrue((self.out / 'report-7' / 'report.json').is_file())
        self.assertFalse((self.out / 'report-8').exists())
        self.assertIn('next: --since 8', output.getvalue())
        self.assertIn('skipped 1 d3d-calls report(s)', output.getvalue())

    def test_cli_push(self):
        self.replies.extend([(200, dict(me=DEV, reports=[dict(id=8, author=self.hub.user, dev_only=1, note=TITLE)])),
                             (200, dict(id=8, files=1)), (500, {})])
        with redirect_stdout(io.StringIO()):
            self.assertEqual(testhub.main(['calls', 'push', str(self.root)]), 0)
            self.assertEqual(testhub.main(['calls', 'push', str(self.file)]), 1)
        self.assertEqual(len(self.requests), 3)


if __name__ == '__main__':
    unittest.main()
