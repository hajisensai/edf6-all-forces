"""Offline companion to worldmap_surface.py. Copy only verified, locally
cached ESA WorldCover v200 compressed classification tiles into EDWC v1.

  python -B tools/worldcover_cache.py [PATH_TO_SURFACE_CACHE] OUTPUT_DIRECTORY
  python -B tools/worldcover_cache.py --list
  python -B tools/worldcover_cache.py --refresh-index STAGED_WORLDMAP_HIRES_DIRECTORY

The input directory contains raw/ and manifest.jsonl. No TIFF overview,
resampling, full raster decode, network access or installation is involved.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import tempfile
import zlib

import _paths  # noqa: F401
import cogread

PACK = "EDF6VehicleCrew.worldcover.bin"
HEADER = struct.Struct("<4s7IQQIIII")
ENTRY = struct.Struct("<IIQII")
SIDE, DENSITY, SHEET = 1024, 12000, 36000
BASE = "https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/"
NAME = re.compile(r"ESA_WorldCover_10m_2021_v200_([NS])(\d\d)([EW])(\d\d\d)_Map\.tif")
CREDIT = ("© ESA WorldCover project 2021 / Contains modified Copernicus Sentinel data (2021) "
          "processed by ESA WorldCover consortium. ESA WorldCover 10 m 2021 v200, "
          "https://doi.org/10.5281/zenodo.7254221, CC BY 4.0 "
          "(https://creativecommons.org/licenses/by/4.0/). Selected cached full-resolution "
          "classification tiles repacked without resampling. Classes mapped at runtime.")


def verified(path: Path, size: int, digest: str) -> bytes:
    if not 0 < size <= 2 * SIDE * SIDE or path.stat().st_size != size:
        raise ValueError(f"unexpected tile length: {path.name}")
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"cached range disagrees with its manifest: {path.name}")
    return data


def discover() -> Path:
    """Find an existing surface cache without unpacking assets or opening a network client."""
    import obj_model
    explicit = os.environ.get("EDF6_WORLDCOVER_CACHE")
    if explicit:
        choices = [Path(explicit)]
    else:
        choices = []
        if hires := os.environ.get("EDF6_WORLDHIRES"):
            choices.append(Path(hires).parent / "worldmap" / "surface")
        choices.extend(Path(base) / "worldmap" / "surface" for base in obj_model.model_roots())
    for folder in choices:
        if ((folder / "manifest.jsonl").is_file() and
                any((folder / "raw").glob("*_ESA_WorldCover_10m_2021_v200_*_Map.tif/0_65536.bin"))):
            return folder
    raise FileNotFoundError("No cached ESA WorldCover v200 fragments. Specify the surface cache directory.")


def raster(head: bytes, name: str, north: int, west: int) -> cogread.Tiff:
    """Check georeferencing before interpreting *any* cached or requested offsets."""
    try:
        tif = cogread.Tiff.open(lambda a,b: head[a:b+1])
    except (KeyError, IndexError, struct.error, OverflowError, ZeroDivisionError) as exc:
        raise ValueError(f"malformed WorldCover header: {name}") from exc
    if not (tif.width == tif.height == SHEET and tif.tile_w == tif.tile_h == SIDE
            and (tif.compression,tif.predictor,tif.bits,tif.samples,tif.sample_format) == (8,1,8,1,1)
            and tif.keys.get(2048) == 4326 and not tif.pixel_is_point
            and all(abs(scale - 1./DENSITY) < 1.e-12 for scale in tif.scale)
            and tif.tie == (0.,0.,0.,float(west),float(north))
            and -180 <= west < 180 and -90 < north <= 90 and not west%3 and not north%3
            and len(tif.offsets) == len(tif.counts) == tif.tiles_across*tif.tiles_down):
        raise ValueError(f"unexpected WorldCover v200 grid: {name}")
    return tif


def inventory(root: Path) -> tuple[list, dict]:
    hashes = {}
    with (root / "manifest.jsonl").open(encoding="utf8") as src:
        for line in src:
            record = json.loads(line)
            url = record["url"]
            if url.startswith(BASE) and NAME.fullmatch(url[len(BASE):]):
                hashes[(url, record["off"], record["size"])] = record["sha256"]
    tiles, sources = [], {}
    for folder in sorted((root / "raw").glob("*_ESA_WorldCover_10m_2021_v200_*_Map.tif")):
        name = folder.name.partition("_")[2]
        match = NAME.fullmatch(name)
        if not match:
            raise ValueError(f"unexpected WorldCover source: {name}")
        ns, lat, ew, lon = match.groups()
        north = (1 if ns=="N" else -1) * int(lat) + 3
        west = (1 if ew=="E" else -1) * int(lon)
        url = BASE + name
        key = (url, 0, cogread.HEADER_BYTES)
        if key not in hashes:
            raise ValueError(f"unverified source: {name}")
        head = verified(folder / f"0_{key[2]}.bin", key[2], hashes[key])
        tif = raster(head,name,north,west)
        sources[url] = {"header_sha256": hashes[key], "tiles": 0}
        for iy in range(tif.tiles_down):
            for ix in range(tif.tiles_across):
                offset,size = tif.tile_range(ix,iy)
                path = folder / f"{offset}_{size}.bin"
                if not path.is_file():
                    continue
                if (url,offset,size) not in hashes:
                    raise ValueError(f"unverified fragment: {path.name}")
                x = (180+west)*DENSITY + ix*SIDE
                y = (90-north)*DENSITY + iy*SIDE
                tiles.append((y,x,path,size,hashes[(url,offset,size)]))
                sources[url]["tiles"] += 1
    if not tiles or len({(y,x) for y,x,*_ in tiles}) != len(tiles):
        raise ValueError("empty or duplicate WorldCover coverage")
    return sorted(tiles), sources


def footprint(x: int, y: int) -> float:
    """Spherical km² of the cached footprint, excluding padding on 3-degree edges."""
    width = min(SIDE, SHEET-x%SHEET)
    height = min(SIDE, SHEET-y%SHEET)
    top = math.radians(90.-y/DENSITY)
    bottom = math.radians(90.-(y+height)/DENSITY)
    return 6371.0088**2 * math.radians(width/DENSITY) * (math.sin(top)-math.sin(bottom))


def build(root: Path, directory: Path) -> dict:
    tiles,sources = inventory(root)
    return write(tiles,sources,directory)


def write(tiles: list, sources: dict, directory: Path, reader=verified) -> dict:
    """Write a sorted EDWC index and its verified Deflate payloads atomically."""
    metadata = {"attribution": CREDIT, "sources": sources, "tiles": len(tiles),
                "footprint_km2": round(sum(footprint(x,y) for y,x,*_ in tiles),3),
                "footprint": "Spherical tile area, without padding. Includes any no-data cells.",
                "fallback": "EDWS first. Missing or invalid WorldCover uses existing imagery and elevation."}
    credit = json.dumps(metadata,ensure_ascii=False,sort_keys=True,separators=(",",":")).encode("utf8")
    size = HEADER.size + len(tiles)*ENTRY.size + len(credit)
    directory.mkdir(parents=True,exist_ok=True)
    target = directory / PACK
    stage = None
    try:
        with tempfile.NamedTemporaryFile(dir=directory,prefix=PACK+".",suffix=".part",delete=False) as out:
            stage = Path(out.name)
            out.seek(size)
            table = bytearray()
            for y,x,path,n,digest in tiles:
                block = reader(path,n,digest)
                table.extend(ENTRY.pack(x,y,out.tell(),n,zlib.crc32(block)))
                out.write(block)
            whole = out.tell()
            out.seek(0)
            out.write(HEADER.pack(b"EDWC",1,SIDE,DENSITY,SHEET,len(tiles),ENTRY.size,len(credit),
                                  HEADER.size,whole,zlib.crc32(table),zlib.crc32(credit),2021,200))
            out.write(table)
            out.write(credit)
            assert out.tell()==size
            out.flush()
            os.fsync(out.fileno())
        stage.replace(target)
    finally:
        if stage is not None:
            stage.unlink(missing_ok=True)
    return {"file": str(target),"bytes": whole,**metadata}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("paths",nargs="*",type=Path,metavar="DIRECTORY")
    parser.add_argument("--list",action="store_true",help="inspect cached metadata and tile coverage without writing")
    parser.add_argument("--refresh-index",action="store_true",help="include EDWC in an existing staging directory's v3 index")
    args = parser.parse_args()
    if args.list:
        if len(args.paths)>1 or args.refresh_index:
            parser.error("--list takes at most one cache path")
        source = args.paths[0] if args.paths else discover()
        rows,sources = inventory(source)
        print(json.dumps(dict(root=str(source),sources=len(sources),tiles=len(rows),
                              footprint_km2=round(sum(footprint(x,y) for y,x,*_ in rows),3)),indent=2))
    else:
        if len(args.paths) not in (1,2):
            parser.error("give an output directory, optionally preceded by a local source cache")
        source = args.paths[0] if len(args.paths)==2 else discover()
        output = args.paths[-1]
        if args.refresh_index:
            import worldhires_pack
            _,why = worldhires_pack.checked(str(output))
            if why:
                parser.error(why)
        report = build(source,output)
        if args.refresh_index:
            worldhires_pack.write_index(str(output))
        print(json.dumps(report,indent=2))
