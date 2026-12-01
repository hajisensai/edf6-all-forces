"""tools/check.py builds what the chosen tests need (build_targets) and configures only when build/ is not configured as
build.cmd would configure it now (configured); test_domains.build_outputs finds the files in build/ a test runs."""
import os
import tempfile

import check
import test_domains

checks = 0


def check_(value, why):
    global checks
    checks += 1
    assert value, why


build = os.path.join(tempfile.gettempdir(), 'edf6-check-targets', 'build')
b = build.replace(os.sep, '/')
tests = [   # test_domains.ctest_tests's
    {'name': 'a_native', 'command': ['C:/py/python.exe', 'D:/r/tests/a_audit.py', f'{b}/a_test.exe'],
     'properties': {'ENVIRONMENT': f'X=1;EDF6_DLL={b}/Mods/Plugins/EDF6VehicleCrew.dll', 'LABELS': 'x'}},
    {'name': 'b', 'command': [f'{b}/b_check.exe'], 'properties': {}},
    {'name': 'b_setup', 'command': [f'{b}/b_fixture.exe', f'--out={b}/fx'], 'properties': {}},
    {'name': 'py', 'command': ['C:/py/python.exe', 'D:/r/tests/py_test.py'], 'properties': {}},
]
check_(test_domains.build_outputs(tests, {'a_native'}, build) == {'a_test.exe', 'Mods/Plugins/EDF6VehicleCrew.dll'},
       'an argument and a property value (after ; and =) in build/')
check_(test_domains.build_outputs(tests, {'py'}, build) == set(), 'a Python test that is given nothing in build/')
check_(test_domains.build_outputs(tests, {'b', 'b_setup'}, build) == {'b_check.exe', 'b_fixture.exe', 'fx'},
       'the command itself and an --x=path')

pool = [   # testpool.ctest_tests's (props)
    {'name': 'a_native', 'props': {}},
    {'name': 'b', 'props': {'FIXTURES_REQUIRED': ['fx']}},
    {'name': 'b_setup', 'props': {'FIXTURES_SETUP': ['fx']}},
    {'name': 'py', 'props': {}},
]
known = {'all', 'offline_checks', 'a_test.exe', 'b_check.exe', 'b_fixture.exe', 'Mods/Plugins/EDF6VehicleCrew.dll',
         'rip_sampler', 'EDF6VehicleCrew', 'b_check'}
sel = {'full': None, 'ctest': ['b'], 'files': ['tools/rip_sampler.cpp', 'src/x.h'], 'cmake': set(),
       'cpp': ({'rip_sampler': {'tools/rip_sampler.cpp'}, 'b_check': {'tools/b_check.cpp'}}, {})}
got = check.build_targets(sel, tests, pool, known, build)
check_(got == ['all', 'b_check.exe', 'b_fixture.exe', 'rip_sampler'],
       f'all, the chosen test and its fixture\'s setup, a tool whose source changed, nothing ninja does not make: {got}')
check_(check.build_targets({**sel, 'full': '--full'}, tests, pool, known, build) == ['all', 'offline_checks'],
       'a full run: every test\'s exe')
check_(check.build_targets({**sel, 'ctest': [], 'files': [], 'cmake': {'edf6vehiclecrew'}}, tests, pool, known, build)
       == ['all', 'EDF6VehicleCrew'], 'a target a CMake change names, whatever its case')

cache = ('CMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_BUILD_TYPE:STRING=RelWithDebInfo\nEDF6_GAME_DIR:PATH=D:/G\n'
         'EDF6_NATIVE_DLL:FILEPATH=D:/G/EDF.dll\nEDF6_SCCACHE:STRING=\nEDF6_COMPILE_CACHE:INTERNAL={took}\n')
defines = ['"-DEDF6_GAME_DIR=D:/G"', '"-DEDF6_NATIVE_DLL=D:/G/EDF.dll"']
with tempfile.TemporaryDirectory() as tmp:
    sccache = os.path.join(tmp, 'sccache.exe')
    open(sccache, 'w').close()
    check_(check.configured(defines, cache.format(took=sccache)), 'the same -D and the compile cache still there')
    check_(check.configured(['"-DEDF6_GAME_DIR=d:/G"', '"-DEDF6_NATIVE_DLL=d:/G/EDF.dll"'], cache.format(took=sccache)),
           'the same game folder, its drive letter lower case (gamedir) where CMake wrote it upper case')
    check_(not check.configured(['"-DEDF6_GAME_DIR="', '"-DEDF6_NATIVE_DLL="'], cache.format(took=sccache)),
           'another game folder: configure again')
    check_(not check.configured(['"-DEDF6_GAME_DIR=D:/H"', '"-DEDF6_NATIVE_DLL=D:/H/EDF.dll"'],
                                cache.format(took=sccache)), 'a different game folder')
    check_(not check.configured(defines, cache.format(took=sccache).replace('RelWithDebInfo', 'Debug')),
           'another build type')
    check_(not check.configured(defines, cache.format(took=os.path.join(tmp, 'gone.exe'))),
           'the sccache it took is gone')
    check_(not check.configured(defines, cache.format(took=sccache).replace('EDF6_COMPILE_CACHE', 'X')),
           'a build folder configured before the compile cache')
    check_(check.configured(defines, cache.format(took='').replace('EDF6_SCCACHE:STRING=', 'EDF6_SCCACHE:STRING=0')),
           'EDF6_SCCACHE=0: none wanted, none taken')

print(f'check_build_targets: {checks} checks')
