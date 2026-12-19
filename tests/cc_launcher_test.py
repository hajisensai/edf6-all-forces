"""tools/cc_launcher.py: a cache hit's /showIncludes lines from another worktree are put back in this one (ninja's header
dependencies), the rest pass as they are; the server environment keeps what is set and is one per job."""
import os
import tempfile

import cc_launcher

checks = 0


def check(value, why):
    global checks
    checks += 1
    assert value, why


with tempfile.TemporaryDirectory() as tmp:
    root = os.path.join(tmp, 'wt-b')
    other = os.path.join(tmp, 'wt-a')
    for base in (root, other):
        os.makedirs(os.path.join(base, 'src', 'gpufx'))
        os.makedirs(os.path.join(base, 'third_party', 'EDFModLoader'))
        for rel in (('src', 'crew.h'), ('src', 'gpufx', 'gpufx.h'), ('third_party', 'EDFModLoader', 'PluginAPI.h')):
            open(os.path.join(base, *rel), 'w').close()
    open(os.path.join(other, 'src', 'only_in_a.h'), 'w').close()
    prefix = 'Note: including file: '
    sdk = r'C:\Program Files (x86)\Windows Kits\10\Include\10.0.22621.0\um\windows.h'
    lines = [f'{prefix}{os.path.join(other, "src", "crew.h")}',
             f'{prefix}   {os.path.join(other, "src", "gpufx", "gpufx.h")}',
             f'{prefix} {os.path.join(other, "third_party", "EDFModLoader", "PluginAPI.h")}',
             f'{prefix}{os.path.join(root, "src", "crew.h")}',
             f'{prefix}{os.path.join(other, "src", "only_in_a.h")}',
             f'{prefix}  {sdk}',
             'crew.cpp',
             r'D:\x\src\crew.cpp(12): warning C4100: unreferenced']
    out = ('\r\n'.join(lines) + '\r\n').encode('latin-1')
    fixed = cc_launcher.fix_includes(out, root, prefix).decode('latin-1').split('\r\n')
    check(fixed[0] == f'{prefix}{os.path.join(root, "src", "crew.h")}', 'another worktree\'s header is put under ROOT')
    check(fixed[1] == f'{prefix}   {os.path.join(root, "src", "gpufx", "gpufx.h")}', 'nested, its indent kept')
    check(fixed[2] == f'{prefix} {os.path.join(root, "third_party", "EDFModLoader", "PluginAPI.h")}', 'a deeper top-level directory')
    check(fixed[3] == lines[3], 'a header under ROOT already: as it is')
    check(fixed[4] == lines[4], 'no such file under ROOT: as it is (ninja then sees a missing input and rebuilds)')
    check(fixed[5] == lines[5], 'the SDK\'s header: as it is')
    check(fixed[6:8] == lines[6:8] and fixed[8] == '', 'other lines and the line ends: as they are')
    check(cc_launcher.fix_includes(b'crew.cpp\r\n', root, prefix) == b'crew.cpp\r\n', 'no include lines: the bytes as they are')
    high = (prefix + 'C:\\caf\xe9\\x.h\r\n').encode('latin-1')
    check(cc_launcher.fix_includes(high, root, prefix) == high, 'any code page byte round-trips')
    # A worktree whose name starts with ROOT's is another worktree.
    sibling = root + '0'
    os.makedirs(os.path.join(sibling, 'src'))
    open(os.path.join(sibling, 'src', 'crew.h'), 'w').close()
    tops = {n.lower() for n in os.listdir(root)}
    check(cc_launcher.rebase(os.path.join(sibling, 'src', 'crew.h'), root, tops) == os.path.join(root, 'src', 'crew.h'),
          'a sibling worktree named like ROOT plus a suffix is rebased')
    check(cc_launcher.rebase(os.path.join(root, 'src', 'crew.h').upper(), root, tops) == os.path.join(root, 'src', 'crew.h').upper(),
          'ROOT matched without case')

saved = {k: os.environ.pop(k) for k in list(os.environ) if k.startswith('SCCACHE_') or k == '_MSPDBSRV_ENDPOINT_'}
try:
    env = cc_launcher.server_env(r'D:\wt\a')
    check(env['SCCACHE_BASEDIRS'] == r'D:\wt\a' and env['SCCACHE_DIR'].endswith('edf6-sccache'), 'basedir and the shared cache')
    port = int(env['SCCACHE_SERVER_PORT'])
    check(40000 <= port < 50000, 'a port outside the excluded and dynamic ranges')
    check(cc_launcher.server_env(r'd:\WT\A')['SCCACHE_SERVER_PORT'] == str(port) or os.name != 'nt', 'the same server whatever the case')
    os.environ['_MSPDBSRV_ENDPOINT_'] = 'edf6-check-1234'
    check(cc_launcher.server_env(r'D:\wt\a')['SCCACHE_SERVER_PORT'] != str(port), 'a job of its own: a server of its own')
    os.environ['SCCACHE_DIR'] = r'E:\cache'
    check(cc_launcher.server_env(r'D:\wt\a')['SCCACHE_DIR'] == r'E:\cache', 'a variable already set wins')
    check(env['SCCACHE_DIRECT'] == '0', 'no preprocessor cache mode: its header list mixes up the worktrees')
    os.environ['SCCACHE_DIRECT'] = '1'
    check(cc_launcher.server_env(r'D:\wt\a')['SCCACHE_DIRECT'] == '0', 'preprocessor cache mode stays off even when asked for')
finally:
    for k in [k for k in os.environ if k.startswith('SCCACHE_') or k == '_MSPDBSRV_ENDPOINT_']:
        del os.environ[k]
    os.environ.update(saved)

check(cc_launcher.main([r'D:\wt\a', 'sccache', 'Note:', 'cl']) == 2, 'no epoch: the usage, nothing run')
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'cmake', 'compiler_cache.cmake'), encoding='utf-8') as f:
    cmake = f.read()
check('cc_launcher.py;epoch=${_edf6_cache_epoch};' in cmake, 'the epoch is the launcher\'s first argument')

print(f'cc_launcher: {checks} checks')
