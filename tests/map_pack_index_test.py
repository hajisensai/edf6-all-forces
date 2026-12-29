"""pylib/map_pack_index.py: the extra map pack index (docs/re/streamworld-objects-re.md §5.7). No game needed.
Plain asserts: python tests/map_pack_index_test.py"""
import map_pack_index as mi

failures = []
checks = 0


def check(ok, what):
    global checks
    checks += 1
    print(('ok   ' if ok else 'FAIL ') + what)
    if not ok:
        failures.append(what)


e = mi.entries_of(['b.mdb', 'a.mdb', 'a.mdb'], ['t.dds'], ['a.hkt', 'a_hk.hkt'], ['map.mapo', 'MAP.MAPB', 'x.fmb'])
check(e == [('mb', 'a.mdb'), ('mb', 'b.mdb'), ('hkt', 'a.hkt'), ('hkt', 'a_hk.hkt'), ('tex', 't.dds'), ('mac', 'x.fmb')],
      'entries: unique, kind then name order, map.mapo / map.mapb left out')
data = mi.write(e)
check(data.startswith(b'EDF6 map pack index 1\n') and data.endswith(b'\n') and b'\r' not in data, 'write: magic line, LF')
check(data.split(b'\n')[1] == b'mb\ta.mdb', 'write: "<kind>\\t<name>"')
check(mi.read(data) == e, 'read(write(x)) == x')
check(mi.read('EDF6 map pack index 1\nmb\tk\u00e4fer.mdb\n'.encode('utf-8')) == [('mb', 'k\u00e4fer.mdb')], 'read: UTF-8 names')
for bad, what in ((b'EDF6 map pack index 2\n', 'another version'), (b'EDF6 map pack index 1\nzz\tx\n', 'an unknown kind'),
                  (b'EDF6 map pack index 1\nmb x\n', 'no tab'), (b'EDF6 map pack index 1\nmb\t\n', 'an empty name')):
    try:
        mi.read(bad)
        check(False, f'read refuses {what}')
    except ValueError:
        check(True, f'read refuses {what}')
try:
    mi.entries_of(['a\tb.mdb'], [], [], [])
    check(False, 'a tab in a name refused')
except ValueError:
    check(True, 'a tab in a name refused')
try:
    mi.write([('zz', 'x')])
    check(False, 'write refuses an unknown kind')
except ValueError:
    check(True, 'write refuses an unknown kind')

print(f'map_pack_index: {checks} checks, {len(failures)} failed')
raise SystemExit(1 if failures else 0)
