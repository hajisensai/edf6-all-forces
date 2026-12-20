"""Seekable ZIP view over the installer's Windows resource, without a full copy."""
import ctypes
import functools
import io
import os
from pathlib import Path
import sys
import zipfile


class Resource(io.RawIOBase):
    def __init__(self, buffer):
        self.data = memoryview(buffer).cast('B').toreadonly()
        self.pos = 0

    def readable(self):
        return True

    def seekable(self):
        return True

    def tell(self):
        return self.pos

    def seek(self, offset, whence=os.SEEK_SET):
        pos = {os.SEEK_SET: 0, os.SEEK_CUR: self.pos, os.SEEK_END: len(self.data)}[whence] + offset
        if pos < 0:
            raise OSError('negative asset offset')
        self.pos = pos
        return pos

    def readinto(self, dst):
        src = self.data[self.pos:self.pos + len(dst)]
        dst[:len(src)] = src
        self.pos += len(src)
        return len(src)


@functools.lru_cache(maxsize=1)
def archive():
    lib = ctypes.CDLL(str(Path(sys._MEIPASS) / 'edf_tiles.dll'))
    locate = lib.edf_assets_v1
    locate.argtypes = [ctypes.POINTER(ctypes.c_uint32)]
    locate.restype = ctypes.c_void_p
    size = ctypes.c_uint32()
    address = locate(ctypes.byref(size))
    if not address or not size.value:
        raise OSError('Missing installer asset resource')
    data = (ctypes.c_ubyte * size.value).from_address(address)
    return zipfile.ZipFile(io.BufferedReader(Resource(data)))


def read(name: str) -> bytes:
    try:
        return archive().read(name)
    except KeyError as exc:
        raise FileNotFoundError(name) from exc
    except zipfile.BadZipFile as exc:
        raise OSError(f'Corrupt installer asset: {name}') from exc
