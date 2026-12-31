"""Offline D3D11 call submission and download against a loopback test site."""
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
MONTH = '2026-12'
TITLE = '[d3d-calls] D3D11 调用记录 ' + MONTH
DEV = dict(role='dev')
RECORD = dict(format=1, plugin='6.7.0', session=SESSION, segment=2, modules=[['EDF.dll', '678CCB46']], rows=[])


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
                     patch.object(testhub, 'Hub', return_value=self.hub),
                     patch.object(time, 'gmtime', return_value=time.struct_time((2026, 12, 31, 23, 59, 59, 3, 365, 0)))):
            mock.start()
            self.addCleanup(mock.stop)

    def test_monthly_report(self):
        other = dict(id=1, author='other', note=TITLE)
        similar = dict(id=2, author=self.hub.user, note=TITLE + ' extra')
        reports = [other, similar]
        own = [dict(id=i, author=self.hub.user, note=TITLE + '\n说明') for i in (12, 8)]
        self.replies.extend([(200, dict(me=DEV, reports=reports)), (200, dict(id=8)), (200, dict(ok=True)),
                             (200, dict(id=8, files=1)), (200, dict(me=DEV, reports=reports + own)), (200, dict(id=8, files=1))])
        output = io.StringIO()
        with redirect_stdout(output), patch.object(self.hub, 'request', wraps=self.hub.request) as send:
            self.assertTrue(testhub.submit_calls(self.paths))
            self.assertEqual(testhub.push_calls(self.hub, self.paths), (8, ARCHIVE))
        self.assertEqual(output.getvalue(), f'D3D11 calls: submitted to report #8 as {ARCHIVE}\n')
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
            self.assertEqual(archive.namelist(), [MEMBER])
            self.assertEqual(archive.read(MEMBER), self.file.read_bytes())
            self.assertEqual(archive.getinfo(MEMBER).date_time, (1980, 1, 1, 0, 0, 0))
            self.assertEqual(archive.getinfo(MEMBER).compress_type, zipfile.ZIP_DEFLATED)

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
        self.replies.append((200, dict(me=dict(role='tester'), reports=[dict(id=8, author=self.hub.user, note=TITLE)])))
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

    def test_pull(self):
        data = io.BytesIO()
        with zipfile.ZipFile(data, 'w', zipfile.ZIP_DEFLATED) as archive:
            archive.writestr('../x.json', b'unsafe')
            archive.writestr('../' + MEMBER, b'unsafe')
            archive.writestr(f'calls-{SESSION}-00.json', b'x' * ((8 << 20) + 1))
            archive.writestr(MEMBER, b'opaque')
        reports = dict(reports=[
            dict(note=TITLE + ' extra', files=[dict(id=1, name=ARCHIVE)]),
            dict(note=testhub.CALLS_TITLE + '2026-11', files=[dict(id=2, name=ARCHIVE)]),
            dict(note=TITLE + '\n说明', files=[dict(id=3, name='../' + ARCHIVE), dict(id=4, name=ARCHIVE)])])
        self.replies.extend([(200, reports), (200, data.getvalue()), (200, reports)])
        dest = self.out / SESSION / MEMBER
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
        self.replies.extend([(200, dict(reports=[dict(note=TITLE, files=[dict(id=7, name=ARCHIVE)])])),
                             (200, data.getvalue())])
        with self.assertRaisesRegex(testhub.HubError, '64 MiB'):
            testhub.pull_calls(self.hub, str(self.out), None)
        self.assertEqual(list(self.out.iterdir()), [])

    def test_pull_skips_bad_archives_and_player_reports(self):
        def packed(session, *names):
            data = io.BytesIO()
            with zipfile.ZipFile(data, 'w') as archive:
                for name in names:
                    archive.writestr(name, b'good')
            return f'd3d-calls-{session}.zip', data.getvalue()

        twice, good = 'b' * 16, 'c' * 16
        with warnings.catch_warnings():
            warnings.simplefilter('ignore', UserWarning)   # the duplicate name is the case under test
            repeated = packed(twice, *[f'calls-{twice}-00.json'] * 2)
        archives = [(ARCHIVE, b'not a zip'), repeated, packed(good, f'calls-{good}-00.json')]
        self.replies.extend([(200, dict(reports=[
            dict(note=TITLE, machine_id='player', files=[dict(id=1, name='d3d-calls-' + 'd' * 16 + '.zip')]),
            dict(note=TITLE, machine_id='', files=[dict(id=i, name=name) for i, (name, _) in enumerate(archives, 2)])])),
            *((200, data) for _, data in archives)])
        output = io.StringIO()
        with redirect_stdout(output):
            self.assertEqual(testhub.main(['calls', 'pull', '--out', str(self.out)]), 1)
        self.assertEqual([p.name for p in self.out.iterdir()], [good])
        self.assertEqual([r[1] for r in self.requests][1:], ['/file/2', '/file/3', '/file/4'])
        self.assertIn(f'1 new file(s) saved, 2 archive(s) skipped ({SESSION}: BadZipFile; {twice}: FileExistsError)',
                      output.getvalue())

    def test_daily_pull(self):
        report = dict(note=TITLE, author='tester', files=[], result='info', case_id=None)
        self.replies.append((200, dict(reports=[dict(report, id=5, machine_id='player'),
                                                dict(report, id=8, machine_id='')])))
        output = io.StringIO()
        with redirect_stdout(output):
            testhub._pull(self.hub, 3, str(self.out))
        self.assertTrue((self.out / 'report-5' / 'report.json').is_file())
        self.assertFalse((self.out / 'report-8').exists())
        self.assertIn('next: --since 8', output.getvalue())
        self.assertIn('skipped 1 d3d-calls report(s)', output.getvalue())

    def test_cli_push(self):
        self.replies.extend([(200, dict(me=DEV, reports=[dict(id=8, author=self.hub.user, note=TITLE)])),
                             (200, dict(id=8, files=1)), (500, {})])
        with redirect_stdout(io.StringIO()):
            self.assertEqual(testhub.main(['calls', 'push', str(self.root)]), 0)
            self.assertEqual(testhub.main(['calls', 'push', str(self.file)]), 1)
        self.assertEqual(len(self.requests), 3)


if __name__ == '__main__':
    unittest.main()
