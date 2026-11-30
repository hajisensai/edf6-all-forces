"""Whether a map model draws anything: a block whose every mesh is alpha-clipped away is an invisible wall, not ground.

The game's map shaders that cut by the albedo's alpha are the `*_Clip` ones (snd_BRDF_Map_Simple_Clip ...): a texel of
alpha 0 is discarded. A mesh drawn with such a shader through an albedo whose top mip level has alpha 0 at every texel
draws no pixel; a model all of whose meshes do so is a collision shell only (IG_CAVE603's
ig_cave603_transparentwall: albedo ig_Teansparent_df.DDS, BC7, every block the reserved mode 0 block, RGBA 0). Digging
such a block would open holes in a barrier no one sees, and its collision is not the floor anyone walks on (that is the
visible model's own), so tools/make_map_underlay.py neither clones nor digs it and tools/make_destruct_data.py leaves
it out (REASON). Every stock map model this takes (all its meshes `*_Clip` over an all-clear albedo): the invisible
walls / boxes ig_cave603_transparentwall, ig_transparentwall, ig_transparentwall01, ig_transparentbox.

    alpha_zero(dds) -> bool                 every texel of the top mip level has alpha 0 (DXT1 / DXT3 / DXT5 / BC7,
                                            uncompressed with an alpha mask; formats without alpha are opaque)
    invisible(rab, models) -> set[str]      the models of the archive that draw nothing
    draws_nothing(md, members) -> bool      every mesh of the MDB is clipped away (`members`: RAB member name, lower
                                            case -> bytes, where its textures are)
"""
from __future__ import annotations

import struct
from typing import Iterable, Mapping

import bc7
import mdb
import texfile

CLIP = '_clip'          # the shader name suffix of the alpha-tested map shaders


def _dxt1_alpha_zero(b: bytes) -> bool:
    c0, c1, idx = struct.unpack_from('<HHI', b)
    # alpha 0 only in the three-colour mode (c0 <= c1), at index 3
    return c0 <= c1 and all((idx >> (2 * i)) & 3 == 3 for i in range(16))


def _dxt3_alpha_zero(b: bytes) -> bool:
    return b[:8] == bytes(8)


def _dxt5_alpha_zero(b: bytes) -> bool:
    a0, a1 = b[0], b[1]
    bits = int.from_bytes(b[2:8], 'little')
    if a0 > a1:
        table = [a0, a1] + [((7 - i) * a0 + i * a1) // 7 for i in range(1, 7)]
    else:
        table = [a0, a1] + [((5 - i) * a0 + i * a1) // 5 for i in range(1, 5)] + [0, 255]
    return all(table[(bits >> (3 * i)) & 7] == 0 for i in range(16))


def _bc7_alpha_zero(b: bytes) -> bool:
    return all(p[3] == 0 for p in bc7.decode_block(b))


_BLOCK = {b'DXT1': (8, _dxt1_alpha_zero), b'DXT3': (16, _dxt3_alpha_zero), b'DXT5': (16, _dxt5_alpha_zero),
          texfile.DX10: (16, _bc7_alpha_zero)}


def alpha_zero(dds: bytes) -> bool:
    """Every texel of the DDS's top mip level has alpha 0 (stops at the first one that does not)."""
    info = texfile.dds_info(dds)
    at = info.data_at
    if info.fourcc:
        if info.fourcc not in _BLOCK:
            return False            # BC4 / BC5: no alpha channel, opaque
        size, zero = _BLOCK[info.fourcc]
        n = max(1, (info.width + 3) // 4) * max(1, (info.height + 3) // 4)
        if len(dds) < at + n * size:
            raise texfile.TextureError('DDS: top mip level cut short')
        return all(zero(dds[at + k * size:at + (k + 1) * size]) for k in range(n))
    pf_flags, = struct.unpack_from('<I', dds, 80)
    amask, = struct.unpack_from('<I', dds, 104)
    if not pf_flags & 0x1 or not amask:     # DDPF_ALPHAPIXELS
        return False
    step = info.bits // 8
    n = info.width * info.height
    if step not in (1, 2, 3, 4) or len(dds) < at + n * step:
        raise texfile.TextureError(f'DDS: {info.bits}-bit pixels, top level cut short or unsupported')
    return all(int.from_bytes(dds[at + k * step:at + (k + 1) * step], 'little') & amask == 0 for k in range(n))


def draws_nothing(md: mdb.Mdb, members: Mapping[str, bytes]) -> bool:
    """Every mesh of `md` is drawn with a `*_Clip` shader through an albedo whose alpha is 0 everywhere. A mesh whose
    material or texture is not there is not known to be clear (the model is taken to draw)."""
    mats = {m.index: m for m in md.materials}
    meshes = [me for o in md.objects for me in o.meshes]
    if not meshes:
        return False
    for me in meshes:
        mat = mats.get(me.material)
        if mat is None or not mat.shader.lower().endswith(CLIP):
            return False
        albedo = [x for x in mat.textures if x.kind == 'albedo']
        if len(albedo) != 1:
            return False
        data = members.get(md.textures[albedo[0].texture].filename.lower())
        if data is None or not alpha_zero(data):
            return False
    return True


REASON = 'draws nothing'    # make_destruct_data's / dig_coverage's reason, map_underlay's MapLookup.refused


class _Members(Mapping[str, bytes]):
    """An archive's members by lower-case name, decompressed when first asked for."""

    def __init__(self, rab: mdb.Rab) -> None:
        self.files = {f.name.lower(): f for f in rab.files}
        self.done: dict[str, bytes] = {}

    def __getitem__(self, k: str) -> bytes:
        if k not in self.done:
            self.done[k] = self.files[k].data
        return self.done[k]

    def __iter__(self):  # noqa: ANN204
        return iter(self.files)

    def __len__(self) -> int:
        return len(self.files)


def invisible(rab: mdb.Rab, models: Iterable[str]) -> set[str]:
    """The models (lower-case def stems, `<model>.mdb` in the archive) of `models` that draw nothing."""
    members = _Members(rab)
    return {m for m in models if m + '.mdb' in members and draws_nothing(mdb.mdb_read(members[m + '.mdb']), members)}
