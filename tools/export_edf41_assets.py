"""Exports an EDF4.1 asset pack (pylib/edf41src.py) from an EDF4.1 install: exactly the EDF4.1 files the install-time
converters read (tools/edf41_maps.py sources: every map's MAC / MAD / RAB, unpacked from 4.1's archives;
tools/edf41_sounds.py sources41: the weapon sound bank, the two voice banks and their lists, the subtitle plugin's text
when that 4.1 has it; tools/edf41_menu_bg.py SOURCES: the HQ background, unpacked from Root.cpk;
pylib/edf41online.py SOURCES: the nine missions 4.1 has only online, from Root.cpk), laid out as EDF4.1 lays them out, and the manifest with each file's size, SHA-256 and EDF4.1
fingerprint. A player without EDF4.1 then gets the 4.1 maps and sounds from it: the share package carries it as the
folder `edf41` next to the installer (or $EDF41_ASSETS names it).

Developer tool; reads EDF4.1 only. Run again into the same folder, it rewrites only files that changed in EDF4.1 (a
file kept is hashed again first). The manifest is removed before anything is written and written last: an export cut
short is no pack (the installer finds none there) until it is run again. Files under the pack's folders that the new
manifest does not list are deleted (they would make the pack refused).

Usage:
  python tools/export_edf41_assets.py OUT [--edf41 DIR]     export (DIR: an EDF4.1 install; default: the one found)
  python tools/export_edf41_assets.py --check OUT [--full]  all sources this installer needs (--full: SHA-256 too);
                                                         exit 1 on any fault, subtitle text optional
  python tools/export_edf41_assets.py OUT --zip ZIP         the ZIP players without EDF4.1 download, and its index
                                                         data/edf41-asset-pack.json; prints the two pins
                                                         tools/installer_edf41.py needs and the upload command
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
import _paths  # noqa: F401  直接运行时补上 PYTHONPATH 的目录
import edf41_maps  # noqa: E402
import edf41_menu_bg  # noqa: E402
import edf41_sounds  # noqa: E402
import edf41online  # noqa: E402
import edf41src  # noqa: E402
import gamedir  # noqa: E402

INDEX = os.path.join(os.path.dirname(HERE), 'data', 'edf41-asset-pack.json')   # the published ZIP (pack_zip)
README = '说明.txt'
README_TEXT = """EDF4.1 素材包（EDF6 全军出击安装器用）

这是从 EDF4.1 里抽出的、安装器转换 4.1 任务地图、4.1 音效 / 语音 / 字幕、4.1 本部背景和 9 个联机任务所需的原始文件（{count} 个，{size}）。
放法：整个 {folder} 文件夹和「EDF6VehicleCrew安装器.exe」放在同一个文件夹里（不要改名，不要只拷一部分）。
没装 EDF4.1 时，安装器会从这里转换；装了 EDF4.1 时，安装器优先用已安装的 EDF4.1。
文件清单与 SHA-256 在 {manifest}；缺文件或文件被改过时，用到它的那张地图或那组声音不会安装，安装器会说明原因。
"""


def wanted() -> list[str]:
    """Every rel the pack holds (subtitle files only when the EDF4.1 has them: export decides)."""
    return [rel for name in edf41_maps.MAPS for rel in edf41_maps.sources(name)] + edf41_sounds.sources41() + \
        list(edf41_menu_bg.SOURCES) + list(edf41online.SOURCES)


def optional_subtitles() -> set[str]:
    """The subtitle plugin's text is optional at export; absent text falls back to cue names at install time."""
    return {'/'.join((*edf41_sounds.PLUGINS, name)) for name in edf41_sounds.CAPTIONS.values()}


def check(out: str, full: bool = False) -> list[str]:
    """A pack this installer installs from: internally consistent, listing every source of the maps, sounds, HQ
    background and online missions. Unlisted subtitle text is optional."""
    faults = edf41src.check(out, full=full)
    try:
        pack = edf41src.pack(out)
    except ValueError:
        return faults
    optional = {edf41src.key(rel) for rel in optional_subtitles()}
    faults += [f'素材包清单里没有当前安装器必需的 {rel}，请重新导出素材包'
               for rel in wanted() if edf41src.key(rel) not in optional and edf41src.key(rel) not in pack.files]
    return faults


def _sha_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, 'rb') as f:
        for block in iter(lambda: f.read(1 << 22), b''):
            h.update(block)
    return h.hexdigest()


def _copy(src: str, dst: str) -> str:
    """`src` copied to `dst` through a temporary file; its SHA-256 (of what was written)."""
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + '.tmp-export'
    h = hashlib.sha256()
    with open(src, 'rb') as i, open(tmp, 'wb') as o:
        for block in iter(lambda: i.read(1 << 22), b''):
            h.update(block)
            o.write(block)
    os.replace(tmp, dst)
    return h.hexdigest()


def _write(dst: str, data: bytes) -> None:
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    tmp = dst + '.tmp-export'
    with open(tmp, 'wb') as f:
        f.write(data)
    os.replace(tmp, dst)


def export(root41: str, out: str, say=print) -> dict:  # noqa: ANN001 - say(str)
    """The pack written to `out` from the EDF4.1 at `root41`; its manifest."""
    if edf41src.is_pack(root41) or not edf41src._is_edf41(root41):
        raise SystemExit(f'{root41} 不是已安装的 EDF4.1（要有 EDF41.exe 和 Root.cpk）')
    if os.path.normcase(os.path.abspath(out)).startswith(os.path.normcase(os.path.abspath(root41)) + os.sep):
        raise SystemExit('输出目录不能在 EDF4.1 目录里面')
    old: dict[str, dict] = {}
    manifest_path = os.path.join(out, edf41src.MANIFEST)
    if edf41src.is_pack(out):
        try:
            old = edf41src.Pack(out).files
        except ValueError:
            old = {}
        os.remove(manifest_path)   # an export cut short leaves no pack
    os.makedirs(out, exist_ok=True)
    archives = edf41_maps.Archives(root41)
    menu = edf41_menu_bg.Source(root41)
    online = edf41online.Source(root41)
    unpacked = {**{rel: menu for rel in edf41_menu_bg.SOURCES}, **{rel: online for rel in edf41online.SOURCES}}
    files: dict[str, dict] = {}
    reused = 0
    for rel in wanted():
        dst = os.path.join(out, *rel.split('/'))
        prev = old.get(edf41src.key(rel))
        if rel.startswith('MAP/'):
            name = rel.split('/', 1)[1]
            source = archives.fingerprint(name)
        elif rel in unpacked:
            source = unpacked[rel].fingerprint(rel)
        else:
            src = os.path.join(root41, *rel.split('/'))
            if not os.path.isfile(src):
                if rel in optional_subtitles():
                    say(f'  没有 {rel}（字幕插件的文本，可选：没有时字幕用台词编号）')
                    continue
                raise SystemExit(f'EDF4.1 缺少 {rel}')
            st = os.stat(src)
            source = [st.st_size, st.st_mtime_ns]
        if prev and prev.get('source') == source and os.path.isfile(dst) and os.path.getsize(dst) == prev['size'] \
                and _sha_file(dst) == prev['sha256']:
            files[rel] = prev
            reused += 1
            continue
        say(f'  导出 {rel}')
        if rel.startswith('MAP/') or rel in unpacked:
            data = archives.read(name) if rel.startswith('MAP/') else unpacked[rel].read(rel)
            _write(dst, data)
            files[rel] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest(), 'source': source}
            del data
        else:
            sha = _copy(src, dst)
            files[rel] = {'size': os.path.getsize(dst), 'sha256': sha, 'source': source}
    listed = {edf41src.key(r) for r in files}
    for top in edf41src.TOP:
        for d, _dirs, names in os.walk(os.path.join(out, top)):
            for n in names:
                rel = os.path.relpath(os.path.join(d, n), out).replace(os.sep, '/')
                if edf41src.key(rel) not in listed:
                    say(f'  删除清单外的 {rel}')
                    os.remove(os.path.join(d, n))
    manifest = {'kind': edf41src.KIND, 'format': edf41src.FORMAT, 'files': files}
    total = sum(e['size'] for e in files.values())
    with open(os.path.join(out, README), 'w', encoding='utf-8') as f:
        f.write(README_TEXT.format(count=len(files), size=f'{total / 2**30:.2f} GB', folder=edf41src.FOLDER,
                                   manifest=edf41src.MANIFEST))
    tmp = manifest_path + '.tmp-export'
    with open(tmp, 'w', encoding='utf-8') as f:
        json.dump(manifest, f, indent=1, ensure_ascii=False)
    os.replace(tmp, manifest_path)
    say(f'素材包：{out}，{len(files)} 个文件（{reused} 个未变），{total} 字节（{total / 2**30:.2f} GB）')
    return manifest


PART = 4 << 20      # the parts the installer fetches (tools/testhub.py share --part-mb 4); at most 999 per file


def pack_zip(out: str, dest: str) -> tuple[dict, str]:
    """The complete pack at `out` as the ZIP that players without EDF4.1 download (tools/installer_edf41.py), its members
    under edf41/. The same pack gives the same bytes. Returns the index of its parts (INDEX) and the manifest's
    SHA-256, whose start is the version that names the public path."""
    faults = check(out)
    if faults:
        raise SystemExit(faults[0])
    with open(os.path.join(out, edf41src.MANIFEST), 'rb') as f:
        manifest = f.read()
    digest = hashlib.sha256(manifest).hexdigest()
    tmp = dest + '.tmp-export'
    with zipfile.ZipFile(tmp, 'w') as z:
        for name in (edf41src.MANIFEST, README, *json.loads(manifest)['files']):
            info = zipfile.ZipInfo(f'{edf41src.FOLDER}/{name}', (1980, 1, 1, 0, 0, 0))
            info.create_system, info.external_attr = 0, 0
            info.compress_type = zipfile.ZIP_STORED if name.lower().endswith('.awb') else zipfile.ZIP_DEFLATED   # HCA audio
            path = os.path.join(out, *name.split('/'))
            info.file_size = os.path.getsize(path)
            with open(path, 'rb') as src, z.open(info, 'w') as dst:
                shutil.copyfileobj(src, dst, 1 << 22)
    os.replace(tmp, dest)
    whole, parts, at = hashlib.sha256(), [], 0
    with open(dest, 'rb') as f:
        while block := f.read(PART):
            whole.update(block)
            parts.append({'name': f'part-{len(parts):03d}', 'offset': at, 'length': len(block),
                          'sha256': hashlib.sha256(block).hexdigest()})
            at += len(block)
    return {'name': os.path.basename(dest), 'size_bytes': at, 'sha256': whole.hexdigest(),
            'part_base_urls': [f'/share/models/{version(digest)}/0'], 'parts': parts}, digest


def version(manifest_sha256: str) -> str:
    return 'edf41-' + manifest_sha256[:12]


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('out')
    ap.add_argument('--edf41', help='an EDF4.1 install (default: $EDF41_DIR, next to EDF6, the Steam libraries)')
    ap.add_argument('--check', action='store_true', help='check all sources this installer requires (subtitle text optional)')
    ap.add_argument('--full', action='store_true', help='with --check: every SHA-256 too')
    ap.add_argument('--zip', metavar='ZIP', help='pack the exported OUT into ZIP and write its index data/edf41-asset-pack.json')
    args = ap.parse_args(argv)
    if args.check:
        faults = check(args.out, full=args.full)
        for why in faults:
            print(why)
        print(f'{len(faults)} 个问题' if faults else '素材包完整' + ('（含 SHA-256）' if args.full else '（大小）'))
        return 1 if faults else 0
    if args.zip:
        archive, digest = pack_zip(args.out, args.zip)
        parts = ',\n'.join(json.dumps(p) for p in archive.pop('parts'))
        with open(INDEX, 'w', encoding='utf-8', newline='\n') as f:   # a part a line
            f.write(json.dumps(archive)[:-1] + ', "parts": [\n' + parts + '\n]}\n')
        print(f"{args.zip}: {archive['size_bytes']} bytes, parts of {PART >> 20} MiB")
        print(f"tools/installer_edf41.py: MANIFEST_SHA = '{digest}'  ARCHIVE_SHA = '{archive['sha256']}'")
        print(f"upload: python tools/testhub.py share \"{args.zip}\" --slot models --version {version(digest)} "
              f"--part-mb {PART >> 20}")
        return 0
    root41 = args.edf41 or gamedir.find_other(gamedir.EDF41, near=gamedir.find())
    if not root41:
        print('没有找到 EDF4.1：用 --edf41 指定')
        return 1
    export(root41, args.out)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
