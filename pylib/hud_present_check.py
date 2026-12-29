"""Verify the HUD in the fixed vehicle and infantry fixtures.

Only analyzes project-local, already captured frames. Never reads the desktop.
The masks are conservative tests for a missing overlay, not pixel references.
"""
from __future__ import annotations

import hashlib
import re
from pathlib import Path


def _readout(im, rect):
    width,height=im.size
    x0,y0,x1,y1=rect
    pixels=im.load()
    green=cyan=0
    for y in range(round(y0*height),round(y1*height),max(1,height//720)):
        for x in range(round(x0*width),round(x1*width),max(1,width//1280)):
            r,g,b=pixels[x,y][:3]
            green+=g>=145 and min(g-r,g-b)>53
            cyan+=g>=150 and b>140 and min(g-r,b-r)>95
    return green,cyan


def _reticle(im, infantry):
    width,height=im.size
    pixels=im.load()
    count=0
    # Infantry uses the fixed red reticle. The tank reticle has a thin
    # white ring over a green aiming reference, with a different radius.
    for y in range(round(.45*height),round(.55*height),max(1,height//720)):
        for x in range(round(.47*width),round(.53*width),max(1,width//1280)):
            r,g,b=pixels[x,y][:3]
            dx,dy=x*1280/width-640,y*720/height-360
            radius=dx*dx+dy*dy
            if infantry:
                count+=80<=radius<=1120 and r>=146 and min(r-b,r-g)>95
            else:
                count+=36<=radius<=180 and min(r,g,b)>200 and max(r,g,b)-min(r,g,b)<40
    return count


def regions(im, layout='tank'):
    if im.mode not in ('RGB','RGBA') or min(im.size)<600:
        raise ValueError('unsupported HUD capture')
    if layout not in ('infantry','tank'):
        raise ValueError('unknown HUD layout')
    infantry=layout=='infantry'
    radar=_readout(im,(.765,0,1,.32))[0]
    if infantry:
        armour=_readout(im,(0,0,.355,.245))[0]
        weapon=_readout(im,(.74,.77,1,.975))[0]
    else:
        armour=_readout(im,(0,.67,.35,1))[0]
        weapon=_readout(im,(.35,.85,.67,1))[1]
    reticle=_reticle(im,infantry)
    return dict(radar=radar,armour=armour,weapon=weapon,reticle=reticle,
                visible=radar>=250 and armour>=100 and weapon>=50 and reticle>=(85 if infantry else 13))


def assess(text: str, frames: list[dict], *, direct: bool=True) -> dict:
    """Match actual MSAA allocation and HUD refresh to the presenting chain."""
    problems=[]
    expected=set(re.findall(r'\bFLIP HUD allocate extent=(\d+x\d+) samples=(\d+/\d+) format=(\d+)',text))
    used=set(re.findall(r'\bFLIP HUD refresh extent=(\d+x\d+) samples=(\d+/\d+) format=(\d+)',text))
    if 'FLIP HUD samples installed=1' not in text or not expected or expected!=used:
        problems.append('unconfirmed HUD target sampling')
    if direct:
        match=re.search(r'\bPRESENT12 direct (\d+x\d+) source_samples=(\d+) format=(\d+) status=00000000 active\b',text)
        if not match or not re.search(r'\bPRESENT12 direct frames=[1-9]\d* ',text):
            problems.append('no actual direct presentation')
            match=None
        if 'PRESENT12 submission failed' in text:
            problems.append('present failed')
    else:
        match=re.search(r'\bFLIP resolved (\d+x\d+) MSAA (\d+) to presentation buffer\b',text)
        if not match or 'PRESENT12 direct ' in text:
            problems.append('no confirmed DX11 resolve')
    if match and not any(size==match[1] and pair.split('/')[0]==match[2]=='8' and
                         (not direct or fmt==match[3]) for size,pair,fmt in used):
        problems.append('HUD samples do not match the original colour target')
    if len(frames)<3 or sum(bool(f['visible']) for f in frames)<3 or not frames[-1]['visible']:
        problems.append('incomplete or missing visible HUD')
    return dict(verified=not problems,problems=problems,direct=direct,frames=frames,
                surfaces=[dict(extent=x,samples=y,format=z) for x,y,z in sorted(used)])


def read_run(directory: Path, text: str, *, direct: bool=True, layout: str='tank') -> dict:
    from PIL import Image
    frames=[]
    for path in sorted((directory/'shots').glob('*.png')):
        if not re.fullmatch(r'\d+\.\d+s\.png',path.name) or float(path.stem[:-1])<15:
            continue
        with Image.open(path) as im:
            result=regions(im,layout)
        frames.append(dict(name=path.name,sha256=hashlib.sha256(path.read_bytes()).hexdigest(),**result))
    return dict(layout=layout,**assess(text,frames,direct=direct))
