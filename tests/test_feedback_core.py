"""The in-game feedback's machine id and log pack (src/feedback_core.h) against the installer's own (tools/testhub.py)."""
import io
import os
import subprocess
import sys
import tempfile
import unittest
import zipfile
from unittest import mock

import testhub

EXE = os.environ.get('EDF6_FEEDBACK_CORE_TEST', '')
GUIDS = ['0a1b2c3d-1111-2222-3333-444455556666', ' 0A1B2C3D-AAAA-BBBB-CCCC-DDDDEEEEFFFF\t']


class FeedbackCore(unittest.TestCase):
    def test_same_machine_and_readable_zip(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'logs.zip')
            out = subprocess.run([EXE, path, *GUIDS], capture_output=True, text=True, timeout=60)
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)
            hashes = [line[5:] for line in out.stdout.splitlines() if line.startswith('HASH ')]
            self.assertEqual(hashes, [testhub.machine_hash(g) for g in GUIDS])
            with zipfile.ZipFile(path) as z:
                self.assertIsNone(z.testzip())
                self.assertEqual(z.namelist(), ['Plugins/EDF6VehicleCrew.log', 'Plugins/中.ini', 'empty.txt'])
                self.assertEqual(z.read('Plugins/EDF6VehicleCrew.log'), b'a' * 100000 + b'\n')
                self.assertEqual(z.read('Plugins/中.ini'), b'k=1\n')
                self.assertEqual(z.read('empty.txt'), b'')

    def test_same_redaction(self):
        ini = ('\ufeff[DirectNet]\r\n; Key=old one\r\nkey = hunter2\r\nPublicAddress=home.example.org:27015\r\nHostAddress=\r\n'
               '[CopyArmor]\r\nKey=F6\r\nNote=10.1.2.3\r\n;[DirectNet]\r\n;Key=older\r\n# key = oldest\r\n[Hail]\r\n;Key=F7\r\nKey=F8\r\n')
        logs = [
            'peer 203.0.113.9:27015 and 203.0.113.9, HOME.example.org up, x.home.example.org no-home.example.org',
            'version 1.2.3.4, build 6.7.8.9 v1.2.3.4 \u7248\u672c 1.2.3.4 1.2.3.4.5 300.1.1.1 at 21:25:07.303 2026-10-01 21:25:07',
            'driver 1.2.3.4:80 (10.0.0.1) [192.168.1.5] 10.0.0.1-10.0.0.9 a-10.0.0.1 127.0.0.1:5 0.0.0.0',
            '[2001:db8::1]:27015 2001:DB8::1 fe80::1%12 ::1 :: ::ffff:192.0.2.1 2001:db8:0:0:0:0:0:9 peer:2001:db8::1. 1:2:3:4:5:6:7',
            'crew::feedback std::abc a::b dead::beef src/plugin.cpp:412 file.h:12 relay.example.net:443 https://api.example.com/x id 00:1A:2B:3C:4D:5E',
            # a name with its port in the last row only, and what EDF6Coop writes without one (direct_net.cpp)
            'joined Late.Example.com and xlate.example.com, a-late.example.com; late.example.com.au',
            "DIRECT cannot resolve host 'nas'; DIRECT refused host 'gone.example.org': the room host advertises gone.example.org",
            "DIRECT HostAddress '\u6211\u7684 pc:x' is not a valid address, host '127.0.0.1' host '' ghost 'kept' host 'open",
            "HOST '127.evil.example' and 127.evil.example, host '2001:db8::1'",
            '1:2' * 150000 + ' ' + 'ab:' * 150000 + ' ' + '::1' * 100000 + ':----- 2001:db8::2:-',
            'up at:tail.example.net:27015: refused, 10.9.8.7:tail.example.net:27015. link late.example.com:27015',
            'AA:BB:CC:DD:EE:FF:00:11 12:34 EDF6.exe:1234 1.5.15-12p 31.0.15.5222 ip=198.51.100.7,198.51.100.8;\xff',
        ]
        data = [b'I' + ini.encode(), b'I' + b'\xff\xfe' + '[directnet]\nKey=\u6697\u53f7\nHostAddress=198.51.100.7'.encode('utf-16-le')]
        data += [b'L' + line.encode('latin-1' if '\xff' in line else 'utf-8') + b'\n' for line in logs]
        mask = testhub.Redactor()
        for d in data:
            mask.learn(d[1:], ini=d[:1] == b'I')
        want = [mask.ini(d[1:]) if d[:1] == b'I' else mask.log(d[1:]) for d in data]
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, 'in.bin')
            with open(path, 'wb') as f:
                f.write(b'\x1e'.join(data))
            self.assertEqual(subprocess.run([EXE, '--redact', path], timeout=60).returncode, 0)
            with open(path, 'rb') as f:
                got = f.read().split(b'\x1e')[:-1]
        self.assertEqual(got, want)
        text = b'\n'.join(got)
        for gone in (b'hunter2', b'old one', '\u6697\u53f7'.encode(), b'203.0.113', b'198.51.100', b'2001:', b'2001:DB8', b'192.0.2.1',
                     b'older', b'oldest', b'joined Late', b'late.example.com.au', b"'nas'", b'gone.example', '\u6211'.encode(), b'evil',
                     b'tail.example', b'10.9.8.7', b'10.0.0.1)', b'relay.example', b'home.example.org:', b'fe80'):
            self.assertNotIn(gone, text)
        for kept in (b'Key=F6', b';Key=<set>', b'# key =<set>', b';Key=F7', b'Key=F8', b'xlate.example.com, a-late.example.com;',
                     b"host '127.0.0.1' host '' ghost 'kept' host 'open", b'; Key=<set>', b'HostAddress=<not set>', b'version 1.2.3.4, build 6.7.8.9 v1.2.3.4', b'1.2.3.4.5',
                     b'21:25:07.303 2026-10-01 21:25:07', b'127.0.0.1:5 0.0.0.0', b' ::1 :: ', b'crew::feedback std::abc a::b',
                     b'src/plugin.cpp:412 file.h:12', b'https://api.example.com/x', b'00:1A:2B:3C:4D:5E', b'1.5.15-12p', b'EDF6.exe:1234'):
            self.assertIn(kept, text)

    def test_the_installer_sends_no_secrets(self):
        with tempfile.TemporaryDirectory() as game, mock.patch.dict(os.environ, {'LOCALAPPDATA': game, 'PROGRAMDATA': game}):
            plugins = os.path.join(game, 'Mods', 'Plugins')
            os.makedirs(plugins)
            for name, data in (('EDF6Coop.ini', b'\xff\xfe' + '[DirectNet]\r\nKey=hunter2\r\nPublicAddress=home.example.org\r\n'.encode('utf-16-le')),
                               ('EDF6Coop.log', b'from 198.51.100.7:27015 home.example.org\nhost \'nas\' late.example.com\n'),
                               ('EDF6VehicleCrew.log', b'room late.example.com:27015\n'),
                               ('Other.ini', b'secret=1\n'), ('Other.log', b'other\n')):
                with open(os.path.join(plugins, name), 'wb') as f:
                    f.write(data)
            data, names = testhub.collect(game)
            with zipfile.ZipFile(io.BytesIO(data)) as z:
                self.assertEqual(z.read('Plugins/EDF6Coop.ini'), b'[DirectNet]\r\nKey=<set>\r\nPublicAddress=<set>\r\n')
                self.assertEqual(z.read('Plugins/EDF6Coop.log'), b"from <addr4>:27015 <addr2>\nhost '<addr1>' <addr3>\n")
                self.assertEqual(z.read('Plugins/EDF6VehicleCrew.log'), b'room <addr3>:27015\n')
            self.assertFalse([n for n in names if 'Other' in n], names)

    def test_limits_match_the_installer(self):
        with open(os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), 'src', 'feedback_core.h'),
                  encoding='utf-8') as f:
            text = f.read()
        for name, value in (('kUploadMost', testhub.FEEDBACK_UPLOAD), ('kLogsMost', testhub.FEEDBACK_LOGS),
                            ('kLogTail', testhub.LOG_TAIL)):
            self.assertIn(f'{name}={value >> 20}u<<20;', text)
        self.assertIn(f'kMachineSalt[]="{testhub.MACHINE_SALT}"', text)


if __name__ == '__main__':
    sys.exit(unittest.main())
