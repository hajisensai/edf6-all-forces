"""Prepare one local map from public grids and OSM geometry for offline use.

A cache hit never contacts an external service. --online sends the selected
area, not any game files, to the named open data providers. No background
polling or fetching occurs in the game.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
from pathlib import Path
import tempfile
import time
import urllib.parse
import urllib.request

import _paths  # noqa: F401
import earth_local_files
import earth_local_osm as osm
import worldcover_fetch as wc
import worlddem_fetch as dem
from earth_ranges import _NoRedirect, atomic_bytes

ENDPOINT = 'https://overpass-api.de/api/interpreter'
LIMIT = 12*1024**2
INTERVAL = 8.
CREDIT = '© OpenStreetMap contributors, ODbL 1.0 https://www.openstreetmap.org/copyright'
VERSION = 1


def queries(lat: float,lon: float) -> dict[str,str]:
    a,b = osm.coordinate(lat,lon)
    def box(metres):
        rad = metres/6371008.8
        dy = math.degrees(rad)
        dx = math.degrees(math.asin(math.sin(rad)/math.cos(math.radians(a))))
        west,east = (b-dx+180.)%360.-180.,(b+dx+180.)%360.-180.
        return ','.join(f'{v:.7f}' for v in (a-dy,west,a+dy,east))
    wide,near = box(1800),box(512)
    parts = {
        'buildings': f'(way["building"]({near});relation["building"]({near}););',
        'roads': f'way["highway"]({wide});',
        'water': (f'(way["natural"="water"]({wide});relation["natural"="water"]({wide});'
                  f'way["waterway"~"^(river|canal|stream|riverbank)$"]({wide}););')}
    return {k:f'[out:json][timeout:50][maxsize:134217728];{s}out geom;' for k,s in parts.items()}


def request(query: str) -> bytes:
    req = urllib.request.Request(ENDPOINT+'?data='+urllib.parse.quote(query,safe=''),
              headers={'User-Agent':'EDF6-local-worldmap/1 (public map data, offline preview)',
                       'Accept':'application/json','Accept-Encoding':'identity'})
    with urllib.request.build_opener(_NoRedirect).open(req,timeout=75) as res:
        if res.status!=200 or res.headers.get('Content-Encoding','identity')!='identity':
            raise ValueError('unexpected Overpass status or encoding')
        data = res.read(LIMIT+1)
    if not 0 < len(data) <= LIMIT:
        raise ValueError('empty or oversized OSM reply')
    return data


def fetch(root: Path, lat: float, lon: float, *, online: bool=False) -> tuple[Path,dict]:
    if type(online) is not bool:
        raise ValueError('online access must be explicit')
    a,b = osm.coordinate(lat,lon)
    plan = queries(a,b)
    key = hashlib.sha256(json.dumps(plan,sort_keys=True).encode()).hexdigest()[:24]
    folder = root/'osm'/key
    requests = downloaded = 0
    for kind,query in plan.items():
        path,note = folder/(kind+'.json'),folder/(kind+'.query.txt')
        if path.exists() and note.exists():
            if (path.stat().st_size>LIMIT or note.stat().st_size>65536 or path.is_symlink() or note.is_symlink()
                    or not note.read_text(encoding='utf8').startswith(ENDPOINT+'\n'+query+'\n')):
                raise ValueError('unrecognised geographic cache entry')
            _,evidence = osm.read_source(folder,kind,a,b)
            if evidence['sha256'] not in note.read_text(encoding='utf8').split():
                raise ValueError('missing OSM cache checksum')
            continue
        if not online:
            raise FileNotFoundError(f'offline, missing regional {kind} cache')
        if requests:
            time.sleep(INTERVAL)
        data = request(query)
        downloaded += len(data)
        requests += 1
        stamp = time.strftime('%Y-%m-%dT%H:%M:%SZ',time.gmtime())
        receipt = f'{ENDPOINT}\n{query}\n{stamp} {hashlib.sha256(data).hexdigest()}\n{CREDIT}\n'.encode('utf8')
        folder.mkdir(parents=True,exist_ok=True)
        # Parse before publication. A transient API error or partial
        # relation must not become a permanent negative cache entry.
        with tempfile.TemporaryDirectory(dir=folder) as d:
            (Path(d)/path.name).write_bytes(data)
            (Path(d)/note.name).write_bytes(receipt)
            osm.read_source(Path(d),kind,a,b)
        atomic_bytes(path,data)
        atomic_bytes(note,receipt)
    return folder,dict(requests=requests,downloaded_bytes=downloaded,licence=CREDIT)


def build(root: Path, output: Path, lat: float, lon: float, *, game: Path, online: bool=False,
          cover: Path|None=None) -> dict:
    """Publish an isolated region only after verifying all native parts."""
    if output.exists():
        raise ValueError('choose an unused survey folder')
    a,b = osm.coordinate(lat,lon)
    if not (game/'EDF.dll').is_file():
        raise ValueError('this regional build needs the original local installation')
    # Coordinates are the exact float values consumed by the range.
    grid = dem.build(root/'earth-cog',output,a,b,online=online)
    surface = wc.build(root/'esa-any'/'cache',output,a,b,online=online,base=cover)
    source,info = fetch(root,a,b,online=online)
    height = output/dem.PACK
    region = 'jp' if 24.<=a<=46. and 123.<=b<=146. else 'eu'
    layer = output/'local'
    survey = osm.build(source,layer,a,b,height=height,game=game,region=region,half=256,outlines=True)
    _,verified = earth_local_files.validate(layer,height,a,b)
    result = dict(version=VERSION,latitude=a,longitude=b,style=region,osm=info,
                  height=grid,cover={k:surface[k] for k in ('sha256','added','matched','requested','downloaded_bytes','requests')},
                  census=verified,height_basis=survey['height_basis'],skipped=survey['skipped'])
    atomic_bytes(output/'verified.json',(json.dumps(result,ensure_ascii=False,indent=2)+'\n').encode('utf8'))
    return result


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('output',type=Path)
    p.add_argument('lat',type=float)
    p.add_argument('lon',type=float)
    p.add_argument('--cache',type=Path,default=Path(__file__).resolve().parents[1]/'build')
    p.add_argument('--game',type=Path,required=True)
    p.add_argument('--base',type=Path)
    p.add_argument('--online',action='store_true',help='allow selected bounding boxes and raster tile requests')
    args = p.parse_args()
    try:
        r = build(args.cache,args.output,args.lat,args.lon,game=args.game,online=args.online,cover=args.base)
    except (OSError,ValueError) as exc:
        p.error(str(exc))
    print(json.dumps(r,ensure_ascii=False,indent=2))


if __name__=='__main__':
    main()
