"""The installer's native helpers (native/*.cpp, one DLL: edf6cmpl.dll), loaded with ctypes. Every function there is a
port of a pure Python reference, the definition of the bytes: the native one gives the same bytes on every input it
accepts, and hands back what it does not (tests/test_native_*.py compare the two). The reference stays the fallback
(a dev checkout without build.cmd), all but BC7's, which is too slow to install with.

  cmpl.cpp         mdb.cmpl_compress / cmpl_decompress        (models, map parts)
  crilayla.cpp     crilayla.decompress                        (every compressed file read from a game's CPK)
  lzss_greedy.cpp  fmb_build.cmpl_fast                        (the SK maps' terrain leaves)
  aabb_tree.cpp    hkcms_build._section_tree, simd_tree       (the SK maps' collision meshes)
  dxt1.cpp         texfile._dxt1_level (texfile_accel)         (every DXT1 texture the installer encodes)
  underlay.cpp     map_underlay._surface / _quad_min / _lower / _gather (the map underlays' height fields)
  bc7.cpp          bc7.encode_level (texfile_accel.bc7_dds)    (the external models' colour maps; no Python fallback:
                                                               bc7.py is the definition, far too slow to install with)
  voxel_bake.cpp   voxel_bake.judge, _touched, _open, _hollows, _grounded (whether a baked building holds: the plugin's own Solve and
                                                               Sound, src/voxel_*.cpp; its surfaces' cells and what is open
                                                               from outside; no Python twin, no fallback)

lib() -> the CDLL, or None. Found beside the frozen installer's modules (build_release bundles it) or in a dev
checkout's build/pylib. A DLL there that does not load raises, every time: never half native, half Python.
"""
from __future__ import annotations

import ctypes
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
NAME = 'edf6cmpl.dll'
_LIB: object = None   # the CDLL once loaded, False when there is none

_PROTOTYPES = {
    'edf6_cmpl_bound': (ctypes.c_size_t, (ctypes.c_size_t,)),
    'edf6_cmpl_compress': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p)),
    'edf6_cmpl_decompress': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_cmpl_decompress_full': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_crilayla_decompress': (ctypes.c_int, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_lzss_greedy_bound': (ctypes.c_size_t, (ctypes.c_size_t,)),
    'edf6_lzss_greedy': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_void_p)),
    'edf6_section_tree': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p)),
    'edf6_simd_tree_nodes': (ctypes.c_size_t, (ctypes.c_size_t,)),
    'edf6_simd_tree': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p)),
    'edf6_dxt1_level': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_void_p)),
    'edf6_bc7_level': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_int)),
    'edf6_underlay_surface': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_double, ctypes.c_double, ctypes.c_double, ctypes.c_int64, ctypes.c_int64,
                                             ctypes.c_void_p)),
    'edf6_underlay_quad_min': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_double, ctypes.c_double, ctypes.c_double, ctypes.c_int64, ctypes.c_int64,
                                              ctypes.c_void_p)),
    'edf6_underlay_lower': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_double, ctypes.c_double, ctypes.c_double, ctypes.c_int64, ctypes.c_int64,
                                           ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)),
    'edf6_underlay_gather': (ctypes.c_int64, (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                              ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int64, ctypes.c_double, ctypes.c_double,
                                              ctypes.c_double, ctypes.c_double, ctypes.c_void_p, ctypes.c_int64)),
    'edf6_png_unfilter': (ctypes.c_int, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_void_p)),
    'edf6_navbake_tiles': (ctypes.c_void_p, (ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t))),
    'edf6_navbake_free': (None, (ctypes.c_void_p,)),
    'edf6_hkcms_triangles': (ctypes.c_int64, (
        ctypes.c_void_p, ctypes.c_void_p,
        ctypes.c_void_p, ctypes.c_size_t, ctypes.c_size_t,
        ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int,
        ctypes.c_void_p, ctypes.c_size_t,
        ctypes.c_void_p, ctypes.c_size_t,
        ctypes.c_void_p, ctypes.c_size_t,
        ctypes.c_void_p, ctypes.c_size_t,
        ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_nav_divide_ring': (ctypes.c_int32, (
        ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32, ctypes.c_double,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32, ctypes.c_int32)),
    'edf6_nav_clip_free': (None, (ctypes.c_void_p,)),
    'edf6_nav_partition_tile': (ctypes.c_void_p, (
        ctypes.c_void_p, ctypes.c_int32,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
        ctypes.c_int32, ctypes.c_double, ctypes.POINTER(ctypes.c_size_t))),
    'edf6_cockpit_exposed': (ctypes.c_int, (
        ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p)),
    'edf6_voxel_sound': (ctypes.c_int, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t),
                                        ctypes.POINTER(ctypes.c_int), ctypes.c_char_p)),
    'edf6_voxel_settle': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p, ctypes.c_size_t,
                                         ctypes.POINTER(ctypes.c_size_t), ctypes.POINTER(ctypes.c_int), ctypes.c_char_p)),
    'edf6_voxel_forms_hash': (ctypes.c_uint64, (ctypes.c_char_p, ctypes.c_size_t)),
    'edf6_voxel_islands': (ctypes.c_ssize_t, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p)),
    'edf6_voxel_build': (ctypes.c_size_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t))),
    'edf6_voxel_hold': (ctypes.c_int, (*(ctypes.c_void_p,) * 7, ctypes.c_int32, ctypes.c_int, ctypes.c_int, ctypes.c_void_p, *(ctypes.POINTER(ctypes.c_size_t),) * 3, ctypes.c_char_p)),
    'edf6_voxel_halves': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)),
    'edf6_voxel_encode': (ctypes.c_ssize_t, (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_voxel_touch': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)),
    'edf6_voxel_open': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
                                       ctypes.c_int32, ctypes.c_int32, ctypes.c_int32, ctypes.c_void_p)),
    'edf6_voxel_stock_find': (ctypes.c_int32, (ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_size_t)),
    'edf6_voxel_stock': (ctypes.c_ssize_t, (ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t), ctypes.c_char_p)),
    'edf6_voxel_forms': (ctypes.c_ssize_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_voxel_solids': (ctypes.c_ssize_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t,
                                             ctypes.POINTER(ctypes.c_size_t))),
    'edf6_voxel_lacking': (ctypes.c_ssize_t, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t,
                                              ctypes.c_void_p, ctypes.c_size_t, ctypes.c_double, ctypes.c_double, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_voxel_measure': (ctypes.c_int, (ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t,
                                          ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t))),
    'edf6_voxel_apart': (ctypes.c_double, (ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p, ctypes.c_size_t)),
    'edf6_voxel_hollows': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_int32, ctypes.c_void_p)),
    'edf6_voxel_grounded': (ctypes.c_int, (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)),
}


def path() -> str:
    base = getattr(sys, '_MEIPASS', None)
    return os.path.join(base, NAME) if base else os.path.join(HERE, '..', 'build', 'pylib', NAME)


def lib() -> ctypes.CDLL | None:
    global _LIB
    if _LIB is None:
        where = path()
        if not (os.name == 'nt' and os.path.isfile(where)):
            _LIB = False
        else:
            loaded = ctypes.CDLL(os.path.abspath(where))
            for name, (restype, argtypes) in _PROTOTYPES.items():
                fn = getattr(loaded, name)   # an older DLL without one of them: AttributeError, not a silent fallback
                fn.restype, fn.argtypes = restype, argtypes
            _LIB = loaded
    return _LIB or None
