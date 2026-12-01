"""Developer-only: the doll drone's new dolls (src/jet_carrier.cpp kDolls) out of Garry's Mod workshop addons into the
model folders the installer builds them from (pylib/doll_model.py):

    <models>/doll_<doll>/<look>.obj / .mtl     each look of the doll in game space and metres (+Y up, +Z its front,
                                               +X its left), standing on its lowest point, centred on x and z, at the
                                               source's own size; one OBJ object, one usemtl group per material
    <models>/doll_<doll>/<look>_<material>.png its materials' colour (the VMT's $basetexture, as it is); with an alpha
                                               channel only when the VMT alpha-tests or is translucent (the installer
                                               makes that material alpha-tested)
    <models>/doll_<doll>/<doll>_<i>.wav        its voice clips, 16-bit PCM 48 kHz mono (the plugin's
                                               <dll name>_doll\\<doll>_<i>.wav, i from 1)
    <models>/doll_<doll>/SOURCE.txt            where it came from

    python tools/prep_gmod_doll.py <doll> <addon .gma or its extracted folder> [--voice <clip> ...] [--out <models>]

The addon is the workshop item's download (steamcmd +workshop_download_item 4000 <id>): a GMA archive of Source engine
files, read as data (MDL / VVD / DX90 VTX for the reference mesh, VMT / VTF for the materials; nothing in it runs). The
VTF textures are decoded by the `srctools` package (pip install srctools; with Pillow), the voices converted by ffmpeg.

Only the reference mesh's default body of each bodygroup is kept (bones and weights dropped: the installer hangs the
whole mesh on the stock doll's `koshi` bone). A compiled model's vertices (VVD) are +Z up with its face towards -Y
(studiomdl turns the reference so), +X its left, in inches: game = (x, z, -y) x 0.0254, a rotation; Source's front faces wind clockwise, OBJ's counter-clockwise, so each triangle
is written reversed (checked against the vertex normals).
"""
from __future__ import annotations

import _paths  # noqa: F401  (entry script: module folders on sys.path)

import argparse
import datetime
import io
import os
import re
import struct
import subprocess
import sys
from dataclasses import dataclass

import obj_model

INCH = 0.0254


@dataclass(frozen=True)
class Doll:
    workshop: int
    title: str
    author: str          # the workshop item's creator (Steam ID 64)
    looks: tuple[tuple[str, str], ...]   # (look, MDL path in the addon)
    voice_note: str      # where its voice clips came from


DOLLS = {
    'nailong': Doll(3394108808, '奶龙 pm/npc', '76561199164011567',
                    (('nailong', 'models/npc/nailong.mdl'),),
                    'the Nailong (奶龙) meme laughs: "nailondaxiao1" and "nailong3" from the workshop\'s Nailong NextBot '
                    'addons 3700151620 and 3394908959'),
    'tomori': Doll(3840118692, '[PM/NPC]高松灯企鹅 | 凑企鹅-Tomori_Penguins', '76561199076184710',
                   tuple((k, f'models/sheepylord/qie/{k}_tomori.mdl') for k in ('kowalski', 'private', 'rico', 'skipper')),
                   'the "gu gu ga ga" meme, MyInstants "gu-gu-ga-ga" (https://www.myinstants.com/)'),
}


def folder(doll: str) -> str:
    return f'doll_{doll}'


# --- the addon's files --------------------------------------------------------------------------------------------

def read_gma(path: str) -> dict[str, bytes]:
    """Every file of a GMA archive, by its lower-case path."""
    b = open(path, 'rb').read()
    if b[:4] != b'GMAD':
        raise SystemExit(f'{path}: not a GMA archive')
    o = 5 + 8 + 8                      # magic + version, steam id, timestamp
    while b[o]:                        # required content (unused)
        o = b.index(b'\0', o) + 1
    o += 1
    for _ in range(3):                 # name, description, author
        o = b.index(b'\0', o) + 1
    o += 4                             # addon version
    entries = []
    while True:
        num, = struct.unpack_from('<I', b, o); o += 4
        if num == 0:
            break
        e = b.index(b'\0', o); name = b[o:e].decode('utf-8', 'replace'); o = e + 1
        size, _crc = struct.unpack_from('<qI', b, o); o += 12
        entries.append((name, size))
    files = {}
    for name, size in entries:
        files[name.replace('\\', '/').lower()] = b[o:o + size]; o += size
    return files


def read_folder(root: str) -> dict[str, bytes]:
    files = {}
    for d, _, names in os.walk(root):
        for n in names:
            p = os.path.join(d, n)
            files[os.path.relpath(p, root).replace('\\', '/').lower()] = open(p, 'rb').read()
    return files


def cstr(b: bytes, o: int) -> str:
    return b[o:b.index(b'\0', o)].decode('utf-8', 'replace')


# --- the reference mesh -------------------------------------------------------------------------------------------

@dataclass
class SourceMesh:
    pos: list[tuple[float, float, float]]
    nrm: list[tuple[float, float, float]]
    uv: list[tuple[float, float]]
    tris: list[tuple[int, int, int, int]]   # three vertex indices and the material (texture index after the skin)
    textures: list[str]
    cdtextures: list[str]


def read_mdl(files: dict[str, bytes], mdl: str) -> SourceMesh:
    """MDL v48/49 + VVD + DX90 VTX: every bodygroup's first non-empty body, LOD 0, skin 0."""
    base = mdl[:-4].lower()
    b = files[base + '.mdl']
    if b[:4] != b'IDST':
        raise SystemExit(f'{mdl}: not a Source model')
    numtex, texidx, numcd, cdidx, numskinref, _numfam, skinidx, numbp, bpidx = struct.unpack_from('<9i', b, 204)
    textures = []
    for i in range(numtex):
        o = texidx + i * 64
        textures.append(cstr(b, o + struct.unpack_from('<i', b, o)[0]))
    cds = [cstr(b, struct.unpack_from('<i', b, cdidx + 4 * i)[0]) for i in range(numcd)]
    skin = list(struct.unpack_from(f'<{numskinref}h', b, skinidx)) if numskinref else []

    vvd = files[base + '.vvd']
    numfix, fixstart, vstart, _tstart = struct.unpack_from('<4i', vvd, 48)
    nlod0, = struct.unpack_from('<i', vvd, 16)
    if numfix:
        order = []
        for k in range(numfix):
            lod, src, n = struct.unpack_from('<3i', vvd, fixstart + 12 * k)
            if lod >= 0:
                order.extend(range(src, src + n))
    else:
        order = list(range(nlod0))
    pos, nrm, uv = [], [], []
    for i in order:
        o = vstart + 48 * i
        pos.append(struct.unpack_from('<3f', vvd, o + 16))
        nrm.append(struct.unpack_from('<3f', vvd, o + 28))
        uv.append(struct.unpack_from('<2f', vvd, o + 40))

    x = files[base + '.dx90.vtx']
    _nbp, bpoff = struct.unpack_from('<ii', x, 28)
    tris = []
    for p in range(numbp):
        po = bpidx + p * 16
        nmod, _, modidx = struct.unpack_from('<3i', b, po + 4)
        xpo = bpoff + p * 8
        _xnm, xmo = struct.unpack_from('<ii', x, xpo)
        models = []
        for mi in range(nmod):
            mo = po + modidx + mi * 148
            nmesh, meshidx, _nverts, vertidx = struct.unpack_from('<4i', b, mo + 72)
            models.append((nmesh, meshidx, vertidx, mo))
        choice = next((ci for ci, m in enumerate(models) if m[0] > 0), None)
        if choice is None:
            continue
        nmesh, meshidx, vertidx, mo = models[choice]
        xmodo = xpo + xmo + choice * 8
        _xnlod, xlodoff = struct.unpack_from('<ii', x, xmodo)
        xlodo = xmodo + xlodoff
        _xnmesh, xmeshoff = struct.unpack_from('<ii', x, xlodo)
        for k in range(nmesh):
            meo = mo + meshidx + k * 116
            mat, _, _mnv, mvo = struct.unpack_from('<4i', b, meo)
            xmeo = xlodo + xmeshoff + k * 9
            nsg, sgoff = struct.unpack_from('<ii', x, xmeo)
            for g in range(nsg):
                sgo = xmeo + sgoff + g * 25
                nv, vo, ni, io_, _ns, _so = struct.unpack_from('<6i', x, sgo)
                vids = [struct.unpack_from('<H', x, sgo + vo + 9 * i + 4)[0] + mvo + vertidx // 48 for i in range(nv)]
                ids = struct.unpack_from(f'<{ni}H', x, sgo + io_)
                m = skin[mat] if skin else mat
                for t in range(0, ni - 2, 3):
                    tris.append((vids[ids[t]], vids[ids[t + 1]], vids[ids[t + 2]], m))
    return SourceMesh(pos, nrm, uv, tris, textures, cds)


# --- the materials ------------------------------------------------------------------------------------------------

def find_vmt(files: dict[str, bytes], cds: list[str], name: str) -> str | None:
    for cd in cds + ['']:
        p = os.path.normpath(os.path.join('materials', cd, name + '.vmt')).replace('\\', '/').lower()
        if p in files:
            return p
    return None


def vmt_key(text: str, key: str) -> str | None:
    m = re.search(r'"?\$' + key + r'"?\s+"?([^"\r\n]+)"?', text, re.I)
    return m.group(1).strip() if m else None


def texture_png(files: dict[str, bytes], vmt: str) -> tuple[bytes, bool]:
    """The VMT's $basetexture as PNG bytes, and whether it keeps its alpha ($alphatest / $translucent)."""
    try:
        from srctools.vtf import VTF
    except ImportError:
        raise SystemExit('needs the srctools package (pip install srctools pillow) to decode VTF textures') from None
    text = files[vmt].decode('utf-8', 'replace')
    tex = vmt_key(text, 'basetexture')
    if not tex:
        raise SystemExit(f'{vmt}: no $basetexture')
    path = ('materials/' + tex.replace('\\', '/') + '.vtf').lower()
    if path not in files:
        raise SystemExit(f'{vmt}: its texture {path} is not in the addon')
    v = VTF.read(io.BytesIO(files[path]))
    v.load()
    alpha = any((vmt_key(text, k) or '0') not in ('0', '') for k in ('alphatest', 'translucent'))
    img = v.get().to_PIL().convert('RGBA' if alpha else 'RGB')
    out = io.BytesIO()
    img.save(out, 'PNG')
    return out.getvalue(), alpha


# --- writing ------------------------------------------------------------------------------------------------------

def game(p: tuple[float, float, float]) -> tuple[float, float, float]:
    return (p[0] * INCH, p[2] * INCH, -p[1] * INCH)


def write_look(files: dict[str, bytes], doll: Doll, look: str, mdl: str, out: str) -> str:
    m = read_mdl(files, mdl)
    used = sorted({v for t in m.tris for v in t[:3]})
    pts = {i: game(m.pos[i]) for i in used}
    lo = [min(p[a] for p in pts.values()) for a in range(3)]
    hi = [max(p[a] for p in pts.values()) for a in range(3)]
    shift = (-(lo[0] + hi[0]) / 2, -lo[1], -(lo[2] + hi[2]) / 2)
    pts = {i: (p[0] + shift[0], p[1] + shift[1], p[2] + shift[2]) for i, p in pts.items()}
    nrms = {i: game(m.nrm[i]) for i in used}

    # Written reversed (a, c, b): its front face's normal cross(c - a, b - a) must agree with the vertex normals.
    agree = 0
    for a, b_, c, _ in m.tris:
        n = obj_model.cross(obj_model.sub(pts[c], pts[a]), obj_model.sub(pts[b_], pts[a]))
        vn = obj_model.add(obj_model.add(nrms[a], nrms[b_]), nrms[c])
        agree += 1 if obj_model.dot(n, vn) > 0 else -1
    if agree <= 0:
        raise SystemExit(f'{mdl}: the triangles disagree with the normals ({agree}): not the expected winding')

    mats: dict[int, str] = {}
    mtl = [f'# {look}: tools/prep_gmod_doll.py from the workshop addon {doll.workshop}']
    for mi in sorted({t[3] for t in m.tris}):
        name = m.textures[mi]
        vmt = find_vmt(files, m.cdtextures, name)
        if vmt is None:
            raise SystemExit(f'{mdl}: material {name} has no VMT in the addon')
        short = re.sub(r'[^0-9A-Za-z_]+', '_', name.split('/')[-1]).lower()
        png, alpha = texture_png(files, vmt)
        tex = f'{look}_{short}.png'
        open(os.path.join(out, tex), 'wb').write(png)
        mats[mi] = f'{look}_{short}'
        mtl += [f'newmtl {mats[mi]}', 'Kd 1 1 1', f'map_Kd {tex}'] + ([f'map_d {tex}'] if alpha else [])
    open(os.path.join(out, look + '.mtl'), 'w', encoding='utf-8', newline='\n').write('\n'.join(mtl) + '\n')

    index = {v: k + 1 for k, v in enumerate(used)}
    lines = [f'# {look}: tools/prep_gmod_doll.py from the Garry\'s Mod workshop addon {doll.workshop} "{doll.title}"',
             f'mtllib {look}.mtl', f'o {look}']
    for i in used:
        lines.append('v %.5f %.5f %.5f' % pts[i])
    for i in used:
        lines.append('vt %.6f %.6f' % (m.uv[i][0], 1.0 - m.uv[i][1]))   # Source's v runs down, OBJ's up
    for i in used:
        lines.append('vn %.5f %.5f %.5f' % obj_model.norm(nrms[i]))
    for mi in sorted(mats):
        lines.append(f'usemtl {mats[mi]}')
        for a, b_, c, tm in m.tris:
            if tm == mi:
                lines.append('f ' + ' '.join(f'{index[v]}/{index[v]}/{index[v]}' for v in (a, c, b_)))
    open(os.path.join(out, look + '.obj'), 'w', encoding='utf-8', newline='\n').write('\n'.join(lines) + '\n')
    return f'{look}: {len(used)} vertices, {len(m.tris)} triangles, {len(mats)} materials, ' \
           f'{hi[0] - lo[0]:.2f} x {hi[1] - lo[1]:.2f} x {hi[2] - lo[2]:.2f} m'


def write_voice(src: str, dst: str) -> None:
    subprocess.run(['ffmpeg', '-hide_banner', '-loglevel', 'error', '-y', '-i', src, '-vn', '-ac', '1', '-ar', '48000',
                    '-c:a', 'pcm_s16le', '-map_metadata', '-1', dst], check=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('doll', choices=sorted(DOLLS))
    ap.add_argument('addon', help='the workshop item\'s .gma, or the folder it was extracted to')
    ap.add_argument('--voice', action='append', default=[], help='a voice clip (any format ffmpeg reads), in order')
    ap.add_argument('--out', default=None, help='the models folder (default: the developer\'s, obj_model.model_roots)')
    a = ap.parse_args()
    doll = DOLLS[a.doll]
    files = read_gma(a.addon) if a.addon.lower().endswith('.gma') else read_folder(a.addon)
    root = a.out or obj_model.model_roots()[-1]
    out = os.path.join(root, folder(a.doll))
    os.makedirs(out, exist_ok=True)
    report = [write_look(files, doll, look, mdl, out) for look, mdl in doll.looks]
    for i, clip in enumerate(a.voice, 1):
        write_voice(clip, os.path.join(out, f'{a.doll}_{i}.wav'))
    looks = ', '.join(f'{look}.obj' for look, _ in doll.looks)
    source = f"""{doll.title}: a doll of EDF6VehicleCrew's doll drone (free mod) ({looks}).

Source: Garry's Mod workshop addon "{doll.title}", https://steamcommunity.com/sharedfiles/filedetails/?id={doll.workshop}
  creator https://steamcommunity.com/profiles/{doll.author}; downloaded {datetime.date.today().isoformat()} with steamcmd
  (workshop_download_item 4000 {doll.workshop}).
Licence: none stated on the workshop page.
Voice: {doll.voice_note}{' (none written)' if not a.voice else ''}.
Changes: the reference mesh's default bodies only, without its bones; turned into the game's axes, metres, standing on
its lowest point and centred; textures as they are, as PNG; voices as 16-bit 48 kHz mono WAV. Converted to the game's
model format by the mod's installer, which hangs the mesh on the stock decoy doll's skeleton.
Made by tools/prep_gmod_doll.py.
"""
    open(os.path.join(out, 'SOURCE.txt'), 'w', encoding='utf-8', newline='\n').write(source)
    sys.stdout.reconfigure(encoding='utf-8')
    for line in report:
        print(line)
    print(f'{len(a.voice)} voice clip(s); written to {out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
