"""Windows file deployment. Keep the journal callback on its original thread."""
import ctypes as c
import functools
import os
from pathlib import Path
import sys


class _Item(c.Structure):
    _fields_ = [('path', c.c_wchar_p), ('units', c.c_size_t),
                ('data', c.c_char_p), ('length', c.c_size_t)]


_Record = c.CFUNCTYPE(c.c_bool, c.c_size_t, c.c_bool)


@functools.lru_cache(maxsize=1)
def kernel():
    root = Path(sys._MEIPASS) if hasattr(sys, '_MEIPASS') else Path(__file__).resolve().parents[1] / 'build' / 'pylib'
    path = root / 'edf_tiles.dll'
    if sys.platform != 'win32' or not path.is_file():
        return None
    fn = getattr(c.CDLL(str(path)), 'edf_deploy_v1', None)
    if fn is not None:
        fn.argtypes = [c.POINTER(_Item), c.c_size_t, _Record, c.POINTER(c.c_size_t)]
        fn.restype = c.c_int
    return fn


def deploy(paths, buffers, record):
    """False means unsupported before any work. Never retry a partial batch."""
    fn = kernel()
    if not fn or not paths or len(paths) != len(buffers) or not all(type(b) is bytes for b in buffers):
        return False
    canonical = [os.path.normcase(os.path.abspath(p)) for p in paths]
    if len(set(canonical)) != len(paths):
        return False  # aliases must compare after the preceding write
    items = (_Item * len(paths))()
    for i, (path, data) in enumerate(zip(paths, buffers)):
        if '\0' in path:
            raise ValueError('embedded null character')
        items[i] = _Item(path, len(path.encode('utf-16-le', 'surrogatepass')) // 2, data, len(data))
    errors = []

    @_Record
    def committed(index, changed):
        try:
            if record is not None:
                record(index, changed)
            return True
        except BaseException as exc:
            errors.append(exc)
            return False

    failed = c.c_size_t()
    code = fn(items, len(items), committed, c.byref(failed))
    if errors:
        raise errors[0]
    if code > 0:
        raise OSError(0, c.FormatError(code), paths[failed.value], code)
    if code:
        raise RuntimeError('Rust deployment interrupted')
    return True
